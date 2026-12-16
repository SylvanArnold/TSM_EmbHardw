/*
 * NOTE: this optmimisation is 100 % AI-generated.
 * I did not have time left to implement it myself and I wanted to see how far we could go in the optimisation
 */

#include <ov7670.h>
#include <stdio.h>
#include <swap.h>
#include <switches.h>
#include <vga.h>

#include <delay.h>
#include <perf.h>

#include <cache.h>
#include <dma.h>
#include <platform.h>
#include <spr.h>
#include <uart.h>

#define WIDTH 640
#define HEIGHT 480
#define WIDTH_DIV_4 (WIDTH / 4) // 32-bit words per sobel line
#define PIXEL_AMOUNT (WIDTH * HEIGHT)
#define SAMPLED_IMAGES 15
#define CPU_FREQ_KHZ 59400 // fixed CPU clock: 59.40 MHz


// two buffers: allow image capture to work in parallel of processing
volatile uint16_t rgb565[2][PIXEL_AMOUNT] __attribute__((aligned(4)));

volatile uint8_t sobel[PIXEL_AMOUNT] __attribute__((aligned(4)));

/*
 * Scratchpad (SPM) + DMA
 *
 * The SPM is 8 KB at 0xC0000000, never cached, 1 cycle per access.
 * The DMA copies whole 32-bit words between SDRAM and the SPM, one transfer at a time.
 *
 * SPM layout:
 *   0x0000 .. 0x13FF : 4 input line slots of 1280 B (RGB565), line y lives in slot y & 3
 *                      3 slots hold the lines being processed, the DMA fills the 4th one
 *   0x1400 .. 0x18FF : 2 output lines of 640 B (sobel), line y is written to buffer y & 1
 *                      the CPU fills one while the DMA copies the other back to SDRAM
 */
#define SPM_BASE        0xC0000000u
#define IN_LINE_WORDS   (WIDTH / 2)   // 320 words: 2 RGB565 pixels per word
#define OUT_LINE_WORDS  (WIDTH / 4)   // 160 words: 4 sobel pixels per word
#define SPM_IN(slot)    (SPM_BASE + (slot) * IN_LINE_WORDS * 4)
#define SPM_OUT(buf)    (SPM_BASE + 4 * IN_LINE_WORDS * 4 + (buf) * OUT_LINE_WORDS * 4)

// words per bus burst: longer bursts mean less overhead, but they hold the bus
// longer for the camera and the VGA, which share the SDRAM
#define DMA_BURST_WORDS 64

#define DMA_STATUS_ERRORS (DMA_ERROR_BIT | DMA_MEM_ALLIGN_ERROR_BIT | DMA_SPM_ALLIGN_ERROR_BIT | \
                           DMA_SPM_OUT_OF_RANGE_ERROR_BIT)

static volatile uint32_t* const dma = (volatile uint32_t*)DMA_BASE_ADDRESS;

// number of status reads that found the DMA still busy: tells how long the CPU waits for the DMA
static uint32_t dma_wait_polls;

// keep the compiler from moving SPM accesses across the DMA control accesses
#define COMPILER_BARRIER() asm volatile("" ::: "memory")

// debug: where the DMA was last waited for, printed if a wait never ends
#define DMA_TIMEOUT_POLLS 2000000u
static const char* dma_stage = "init";
static uint32_t dma_stage_line;

static void __attribute__((noinline, noreturn)) dma_timeout(void) {
    printf("DMA TIMEOUT in stage '%s', line %lu\n", dma_stage, (unsigned long)dma_stage_line);
    printf("  mem addr  : 0x%08lx\n", (unsigned long)dma[MEMORY_ADDRESS_ID]);
    printf("  spm addr  : 0x%08lx\n", (unsigned long)dma[SPM_ADDRESS_ID]);
    printf("  words     : %lu\n", (unsigned long)dma[TRANSFER_SIZE_ID]);
    printf("  status    : 0x%02lx\n", (unsigned long)dma[START_STATUS_ID]);
    while (1)
        ;
}

static inline void dma_wait(void) {
    COMPILER_BARRIER();
    uint32_t n = 0;
    while (dma[START_STATUS_ID] & DMA_BUSY_BIT) {
        if (++n == DMA_TIMEOUT_POLLS)
            dma_timeout();
    }
    dma_wait_polls += n;
    COMPILER_BARRIER();
}

// the DMA refuses register writes while busy (bus error), so wait first
static inline void dma_start(uint32_t mem, uint32_t spm, uint32_t words, uint32_t direction) {
    dma_wait();
    dma[MEMORY_ADDRESS_ID] = mem;
    dma[SPM_ADDRESS_ID] = spm;
    dma[TRANSFER_SIZE_ID] = words;
    dma[START_STATUS_ID] = direction;
    COMPILER_BARRIER();
}

// bits 9:8 = 0: set the burst size (in words - 1)
static void dma_set_burst(uint32_t words) {
    dma_wait();
    dma[START_STATUS_ID] = (words - 1) & 0xFF;
}

// line y of the frame -> its input slot
static inline void dma_fetch_line(const volatile uint16_t* frame, uint32_t y) {
    dma_start((uint32_t)(frame + y * WIDTH), SPM_IN(y & 3), IN_LINE_WORDS, DMA_FROM_MEM_TO_SPM);
}

// output buffer of line y -> sobel line y
static inline void dma_store_line(uint32_t y) {
    dma_start((uint32_t)(sobel + y * WIDTH), SPM_OUT(y & 1), OUT_LINE_WORDS, DMA_FROM_SPM_TO_MEM);
}

// the DMA registers are read straight from the bus: check that what we write is what we read
static void dma_selftest(void) {
    dma_wait();
    dma[MEMORY_ADDRESS_ID] = 0x12345678;
    uint32_t r = dma[MEMORY_ADDRESS_ID];
    if (r == 0x12345678)
        printf("DMA register check OK\n");
    else
        printf("DMA register check FAILED: wrote 0x12345678, read 0x%08lx (byte order?)\n", (unsigned long)r);
}

static void dma_check_status(const char* where) {
    uint32_t s = dma[START_STATUS_ID];
    if (s & DMA_STATUS_ERRORS)
        printf("DMA error after %s: status 0x%02lx\n", where, (unsigned long)s);
}

// single CI: grayscale + sobel (grayscaleSobelFilter, id 66)
#define GRAYSCALE_SOBEL_CI "0x42"

#define SOBEL_RESET_FLAG  (1u << 31)
#define SOBEL_LOAD_FLAG   (1u << 30)

// back to IDLE
static inline void sobel_reset(void) {
    uint32_t r;
    asm volatile("l.nios_rrr %[r],%[a],%[b]," GRAYSCALE_SOBEL_CI
                 : [r] "=r"(r)
                 : [a] "r"(SOBEL_RESET_FLAG), [b] "r"(0));
    (void)r;
}

// load one of the first two columns of a line (call twice)
static inline void sobel_load(uint32_t a, uint32_t b) {
    uint32_t r;
    asm volatile("l.nios_rrr %[r],%[a],%[b]," GRAYSCALE_SOBEL_CI
                 : [r] "=r"(r)
                 : [a] "r"(SOBEL_LOAD_FLAG | a), [b] "r"(b));
    (void)r;
}

// give the next column, slide the window, return 0xFF/0x00 for the previous column
static inline uint32_t sobel_ci(uint32_t a, uint32_t b) {
    uint32_t r;
    asm volatile("l.nios_rrr %[r],%[a],%[b]," GRAYSCALE_SOBEL_CI
                 : [r] "=r"(r)
                 : [a] "r"(a), [b] "r"(b));
    return r;
}

/*
 * One SPM word holds two RGB565 pixels (big endian): pixel x in [31:16], pixel x+1 in [15:0].
 * The CI wants A[15:0] = top pixel, B[31:16] = middle pixel, B[15:0] = bottom pixel.
 * A[31:30] are the reset/load flags, so the top pixel must be masked to 16 bits.
 */
#define COL_HI(t, m, b) sobel_ci((t) >> 16, ((m) & 0xFFFF0000u) | ((b) >> 16))
#define COL_LO(t, m, b) sobel_ci((t) & 0xFFFFu, ((m) << 16) | ((b) & 0xFFFFu))

// output words k0 .. k1-1 of a line (pixels 4k .. 4k+3, fed with columns 4k+1 .. 4k+4).
// On entry t/m/b hold input word 2*k0 (its low half is column 4k0+1), on exit word 2*k1.
static inline void sobel_words(const uint32_t* T, const uint32_t* M, const uint32_t* B, uint32_t* out,
                               uint32_t k0, uint32_t k1, uint32_t* t, uint32_t* m, uint32_t* b) {
    uint32_t tc = *t, mc = *m, bc = *b;
    for (uint32_t k = k0; k < k1; k++) {
        uint32_t r0 = COL_LO(tc, mc, bc);                // column 4k+1 -> pixel 4k
        uint32_t t1 = T[2 * k + 1], m1 = M[2 * k + 1], b1 = B[2 * k + 1];
        uint32_t r1 = COL_HI(t1, m1, b1);                // column 4k+2 -> pixel 4k+1
        uint32_t r2 = COL_LO(t1, m1, b1);                // column 4k+3 -> pixel 4k+2
        tc = T[2 * k + 2]; mc = M[2 * k + 2]; bc = B[2 * k + 2];
        uint32_t r3 = COL_HI(tc, mc, bc);                // column 4k+4 -> pixel 4k+3
        out[k] = (r0 << 24) | (r1 << 16) | (r2 << 8) | r3;
    }
    *t = tc; *m = mc; *b = bc;
}

// grayscale + sobel of one line, entirely from/to the SPM.
// T/M/B: the lines above, at and below, out: the output buffer.
// store_line >= 0: line whose output is sent to SDRAM halfway through, so that this
// transfer does not delay the next fetch (the DMA has only one channel).
// The first and last pixel of a line are 0.
static void sobelFilterLineSpm(const uint32_t* T, const uint32_t* M, const uint32_t* B, uint32_t* out,
                               int32_t store_line) {
    uint32_t t = T[0], m = M[0], b = B[0];
    sobel_load(t >> 16, (m & 0xFFFF0000u) | (b >> 16));   // column 0
    sobel_load(t & 0xFFFFu, (m << 16) | (b & 0xFFFFu));   // column 1

    // first word: pixels 0..3, pixel 0 has no left neighbour
    t = T[1]; m = M[1]; b = B[1];
    uint32_t r1 = COL_HI(t, m, b);                        // column 2 -> pixel 1
    uint32_t r2 = COL_LO(t, m, b);                        // column 3 -> pixel 2
    t = T[2]; m = M[2]; b = B[2];
    uint32_t r3 = COL_HI(t, m, b);                        // column 4 -> pixel 3
    out[0] = (r1 << 16) | (r2 << 8) | r3;

    // middle words, split in two halves around the output transfer
    sobel_words(T, M, B, out, 1, OUT_LINE_WORDS / 2, &t, &m, &b);
    if (store_line >= 0)
        dma_store_line((uint32_t)store_line);
    sobel_words(T, M, B, out, OUT_LINE_WORDS / 2, OUT_LINE_WORDS - 1, &t, &m, &b);

    // last word: t/m/b hold input word 318, the last pixel has no right neighbour
    uint32_t r0 = COL_LO(t, m, b);                        // column 637 -> pixel 636
    t = T[IN_LINE_WORDS - 1]; m = M[IN_LINE_WORDS - 1]; b = B[IN_LINE_WORDS - 1];
    r1 = COL_HI(t, m, b);                                 // column 638 -> pixel 637
    r2 = COL_LO(t, m, b);                                 // column 639 -> pixel 638
    out[OUT_LINE_WORDS - 1] = (r0 << 24) | (r1 << 16) | (r2 << 8);
}

/*
 * Sobel of a whole frame.
 * Iteration y: wait for the DMA (lines y-1, y, y+1 are in the SPM), start fetching line y+2
 * into the slot of line y-2, process line y, and halfway through send line y-1 to SDRAM.
 * The DMA reads/writes the SDRAM directly, so no cache flush is needed.
 */
static void sobelFilterFrame(const volatile uint16_t* frame) {
    // lines 0, 1, 2 are contiguous in SDRAM and go to slots 0, 1, 2: one transfer
    dma_stage = "prologue fetch";
    dma_stage_line = 0;
    dma_start((uint32_t)frame, SPM_IN(0), 3 * IN_LINE_WORDS, DMA_FROM_MEM_TO_SPM);

    for (uint32_t y = 1; y < HEIGHT - 1; y++) {
        dma_stage = "line loop";
        dma_stage_line = y;
        dma_wait();
        if (y + 2 < HEIGHT)
            dma_fetch_line(frame, y + 2);

        sobelFilterLineSpm((const uint32_t*)SPM_IN((y - 1) & 3),
                           (const uint32_t*)SPM_IN(y & 3),
                           (const uint32_t*)SPM_IN((y + 1) & 3),
                           (uint32_t*)SPM_OUT(y & 1),
                           (y > 1) ? (int32_t)(y - 1) : -1);
    }
    dma_stage = "last store";
    dma_store_line(HEIGHT - 2);
    dma_wait();
}

void cache_init(){
    icache_enable(0);
    dcache_enable(0);

    // the config fields are only taken when CACHE_FLUSH (bit 29) is 0
    icache_write_cfg(CACHE_SIZE_8K | CACHE_TWO_WAY | CACHE_REPLACE_LRU);
    dcache_write_cfg(CACHE_SIZE_8K | CACHE_FOUR_WAY | CACHE_REPLACE_LRU | CACHE_WRITE_BACK | CACHE_MESI | CACHE_SNARFING_ENABLE);

    icache_enable(1);
    dcache_enable(1);

    // the flush only runs on an enabled cache
    dcache_flush();

    cache_printinfo(dcache_read_cfg());
}

// Reset the CPU back into the BIOS so the next program can be uploaded without
// pressing the reset button. Writing any value to SPR 0xE00E (group 28, reg 14)
// resets only the CPU; SDRAM and peripherals keep their state.
static void __attribute__((noreturn)) soft_reset(void) {
    printf("Program finished, resetting CPU\n");
    uart_wait_tx((volatile char*)UART_BASE); // let the UART send the last characters
    SPR_WRITE(0xE00E, 1);
    while (1)
        ;
}

// performance counters used for the cache statistics
#define CNT_INSTR   PERF_COUNTER_0 // executed instructions -> CPI
#define CNT_DACCESS PERF_COUNTER_1 // cached D$ reads + writes
#define CNT_DMISS   PERF_COUNTER_2 // D$ misses
#define CNT_DSTALL  PERF_COUNTER_3 // cycles the pipeline is stalled by the D$
#define CNT_IMISS   PERF_COUNTER_4 // I$ misses

// The masks can only be written while profiling is stopped, so call this
// once before the first perf_start(). perf_start() resets all counters.
static void perf_setup_cache_counters(void) {
    perf_stop();
    perf_set_mask(CNT_INSTR, PERF_EXECUTED_INSTRUCTIONS_MASK);
    // a mask with several events counts the cycles where any of them is active;
    // the D$ handles one access per cycle, so this is reads + writes
    perf_set_mask(CNT_DACCESS, PERF_DCACHE_CACHE_READ_MASK | PERF_DCACHE_CACHE_WRITE_MASK);
    perf_set_mask(CNT_DMISS, PERF_DCACHE_MISS_MASK);
    perf_set_mask(CNT_DSTALL, PERF_DCACHE_PIPE_STALL_MASK);
    perf_set_mask(CNT_IMISS, PERF_ICACHE_MISS_MASK);
}

// Counter for cache stats
struct stats_counter{
    uint64_t counts;
    uint64_t cycles;
    uint64_t instr;
    uint64_t daccess;
    uint64_t dmiss;
    uint64_t dstall;
    uint64_t imiss;
    uint64_t dma_polls;
};

static struct stats_counter spm_dma_stats;


static void count_stats(struct stats_counter* counter){
    counter->counts++;
    counter->cycles += perf_read_counter(PERF_COUNTER_RUNTIME);
    counter->instr += perf_read_counter(CNT_INSTR);
    counter->daccess += perf_read_counter(CNT_DACCESS);
    counter->dmiss += perf_read_counter(CNT_DMISS);
    counter->dstall += perf_read_counter(CNT_DSTALL);
    counter->imiss += perf_read_counter(CNT_IMISS);
    counter->dma_polls += dma_wait_polls;
}

static void count_reset(struct stats_counter* counter){
    counter->counts = 0;
    counter->cycles = 0;
    counter->instr = 0;
    counter->daccess = 0;
    counter->dmiss = 0;
    counter->dstall = 0;
    counter->imiss = 0;
    counter->dma_polls = 0;
}

static void perf_print_stats(const char* name, const struct stats_counter* counter) {

    // Compute average over total cycles
    uint64_t cycles = counter->cycles / counter->counts;
    uint64_t instr = counter->instr / counter->counts;
    uint64_t daccess = counter->daccess / counter->counts;
    uint64_t dmiss = counter->dmiss / counter->counts;
    uint64_t dstall = counter->dstall / counter->counts;
    uint64_t imiss = counter->imiss / counter->counts;
    uint64_t dma_polls = counter->dma_polls / counter->counts;

    uint64_t cpi = instr ? (cycles * 100) / instr : 0;              // x100
    uint64_t dmiss_rate = daccess ? (dmiss * 10000) / daccess : 0;  // % x100
    uint64_t dstall_pct = cycles ? (dstall * 10000) / cycles : 0;   // % x100
    uint64_t cpp = (cycles * 100) / PIXEL_AMOUNT;                   // x100

    printf("--- %s ---\n", name);
    printf("  cycles             : %llu\n", cycles);
    printf("  cycles/pixel       : %llu.%02llu\n", cpp / 100, cpp % 100);
    printf("  instructions       : %llu\n", instr);
    printf("  CPI                : %llu.%02llu\n", cpi / 100, cpi % 100);
    printf("  D$ accesses        : %llu\n", daccess);
    printf("  D$ misses          : %llu\n", dmiss);
    printf("  D$ miss rate       : %llu.%02llu %%\n", dmiss_rate / 100, dmiss_rate % 100);
    printf("  D$ stall cycles    : %llu (%llu.%02llu %% of cycles)\n", dstall,
          dstall_pct / 100, dstall_pct % 100);
    printf("  I$ misses          : %llu\n", imiss);
    printf("  DMA busy polls     : %llu (status reads while waiting for the DMA)\n", dma_polls);
    const uint32_t freq_khz = CPU_FREQ_KHZ;
    uint64_t us = (cycles * 1000) / freq_khz;
    printf("  CPU frequency      : %lu kHz\n", (unsigned long)freq_khz);
    printf("  execution time     : %llu.%03llu ms\n", us / 1000, us % 1000);
    // processed images per second: freq_khz * 1000 / cycles, x100 for two decimals
    uint64_t fps = cycles ? ((uint64_t)freq_khz * 100000) / cycles : 0;
    printf("  images/second      : %llu.%02llu\n", fps / 100, fps % 100);
}

int main() {

    printf("Starting camera software profiling program (single CI + SPM/DMA)\n");

    volatile uint32_t* switches = (uint32_t*)SWITCHES_BASE_ADDRESS;
    volatile uint32_t* vga = (uint32_t*)VGA_BASE_ADDRESS;
    (void)switches;

    vga_clear();

    printf("Initialising camera (this takes up to 3 seconds)!\n");

    camParameters camParams = initOv7670(VGA);

    printf("Done!\n");
    printf("NrOfPixels : %d\n", camParams.nrOfPixelsPerLine);
    printf("NrOfLines  : %d\n", camParams.nrOfLinesPerImage);
    printf("PCLK (kHz) : %d\n", camParams.pixelClockInkHz);
    printf("FPS        : %d\n", camParams.framesPerSecond);

    // enable the caches only after the camera is configured: the camera init
    // (I2C + delay + camera CIs) returns 0/garbage when run with the caches on
    cache_init();

    dma_selftest();
    dma_set_burst(DMA_BURST_WORDS);

    // Display configuration
    vga[0] = swap_u32(camParams.nrOfPixelsPerLine);

    perf_setup_cache_counters();
    sobel_reset();

    count_reset(&spm_dma_stats);

    // start filling the first buffer before entering the loop
    takeSingleImageNonBlocking((uint32_t)&rgb565[0][0]);

    for(int i = 0; i < SAMPLED_IMAGES; i++){

        // buffer captured during the previous iteration, processed in this one
        const uint32_t idxBuffer = i & 1;

        dma_wait_polls = 0;
        perf_start();
        // wait until the camera has finished writing the current buffer
        waitForNextImage();

        // let the camera fill the other buffer while this one is processed
        takeSingleImageNonBlocking((uint32_t)&rgb565[idxBuffer ^ 1][0]);

        vga[1] = swap_u32(camParams.nrOfLinesPerImage);
        vga[2] = swap_u32(2);
        vga[3] = swap_u32((uint32_t)&sobel[0]);

        if (i == 0)
            printf("frame 0: image received, starting DMA processing\n");

        // the pixels never go through the D$: no flush before or after
        sobelFilterFrame(rgb565[idxBuffer]);

        perf_stop();
        if (i == 0) {
            printf("frame 0 done\n");
            dma_check_status("first frame");
        }
        delay_blocking_usec(1);
        count_stats(&spm_dma_stats);
    }
    perf_print_stats("Total pipeline perf (Capture, single CI + SPM/DMA)", &spm_dma_stats);
    //soft_reset();
    return 0;
}
