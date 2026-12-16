#include <ov7670.h>
#include <stdio.h>
#include <swap.h>
#include <switches.h>
#include <vga.h>

#include <delay.h>
#include <perf.h>

#include <cache.h>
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
volatile uint16_t rgb565[2][PIXEL_AMOUNT];

volatile uint8_t sobel[PIXEL_AMOUNT];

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

// feed the column x of three RGB565 lines into the CI
//   A[15:0] = top pixel, B[31:16] = middle pixel, B[15:0] = bottom pixel
static inline uint32_t sobel_col(const uint16_t* top, const uint16_t* mid, const uint16_t* bot, uint32_t x) {
    return sobel_ci(top[x], ((uint32_t)mid[x] << 16) | bot[x]);
}

// compute grayscale + sobel on a single line, straight from the RGB565 frame.
// The CI keeps two columns; each call adds column x and returns the result of pixel x-1.
// WIDTH must be a multiple of 4 and >= 8. The first and last pixel of a line are 0.
// frame: the RGB565 capture buffer, line: 1 .. HEIGHT-2
static void sobelFilterLine(const volatile uint16_t* frame, uint32_t line) {

    uint32_t* dst = (uint32_t*)sobel + line * WIDTH_DIV_4;

    const uint16_t* mid = (const uint16_t*)frame + line * WIDTH;
    const uint16_t* top = mid - WIDTH;
    const uint16_t* bot = mid + WIDTH;

    // load columns 0 and 1
    sobel_load(top[0], ((uint32_t)mid[0] << 16) | bot[0]);
    sobel_load(top[1], ((uint32_t)mid[1] << 16) | bot[1]);

    // first word: pixels 0..3, pixel 0 has no left neighbour
    uint32_t r1 = sobel_col(top, mid, bot, 2);
    uint32_t r2 = sobel_col(top, mid, bot, 3);
    uint32_t r3 = sobel_col(top, mid, bot, 4);
    dst[0] = (r1 << 16) | (r2 << 8) | r3;

    // middle pixels
    for (uint32_t x = 4; x < WIDTH - 4; x += 4) {
        uint32_t r0 = sobel_col(top, mid, bot, x + 1);
        r1 = sobel_col(top, mid, bot, x + 2);
        r2 = sobel_col(top, mid, bot, x + 3);
        r3 = sobel_col(top, mid, bot, x + 4);
        dst[x >> 2] = (r0 << 24) | (r1 << 16) | (r2 << 8) | r3;
    }

    // last word: the last pixel has no right neighbour
    uint32_t r0 = sobel_col(top, mid, bot, WIDTH - 3);
    r1 = sobel_col(top, mid, bot, WIDTH - 2);
    r2 = sobel_col(top, mid, bot, WIDTH - 1);
    dst[WIDTH_DIV_4 - 1] = (r0 << 24) | (r1 << 16) | (r2 << 8);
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
};

/*
static struct stats_counter grayscale_stats;
static struct stats_counter sobel_stats;
*/
static struct stats_counter cache_opt_stats;


static void count_stats(struct stats_counter* counter){
    counter->counts++;
    counter->cycles += perf_read_counter(PERF_COUNTER_RUNTIME);
    counter->instr += perf_read_counter(CNT_INSTR);
    counter->daccess += perf_read_counter(CNT_DACCESS);
    counter->dmiss += perf_read_counter(CNT_DMISS);
    counter->dstall += perf_read_counter(CNT_DSTALL);
    counter->imiss += perf_read_counter(CNT_IMISS);
}

static void count_reset(struct stats_counter* counter){
    counter->counts = 0;
    counter->cycles = 0;
    counter->instr = 0;
    counter->daccess = 0;
    counter->dmiss = 0;
    counter->dstall = 0;
    counter->imiss = 0;
}

static void perf_print_stats(const char* name, const struct stats_counter* counter) {

    // Compute average over total cycles
    uint64_t cycles = counter->cycles / counter->counts;
    uint64_t instr = counter->instr / counter->counts;
    uint64_t daccess = counter->daccess / counter->counts;
    uint64_t dmiss = counter->dmiss / counter->counts;
    uint64_t dstall = counter->dstall / counter->counts;
    uint64_t imiss = counter->imiss / counter->counts;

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
    const uint32_t freq_khz = CPU_FREQ_KHZ;
    uint64_t us = (cycles * 1000) / freq_khz;
    printf("  CPU frequency      : %lu kHz\n", (unsigned long)freq_khz);
    printf("  execution time     : %llu.%03llu ms\n", us / 1000, us % 1000);
    // processed images per second: freq_khz * 1000 / cycles, x100 for two decimals
    uint64_t fps = cycles ? ((uint64_t)freq_khz * 100000) / cycles : 0;
    printf("  images/second      : %llu.%02llu\n", fps / 100, fps % 100);
}

int main() {

    printf("Starting camera software profiling program (single grayscale+sobel custom instruction)\n");

    volatile uint32_t* switches = (uint32_t*)SWITCHES_BASE_ADDRESS;
    volatile uint32_t* vga = (uint32_t*)VGA_BASE_ADDRESS;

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

    // Display configuration
    vga[0] = swap_u32(camParams.nrOfPixelsPerLine);

    //perf_init();
    perf_setup_cache_counters();
    sobel_reset();

    count_reset(&cache_opt_stats);

    // start filling the first buffer before entering the loop
    takeSingleImageNonBlocking((uint32_t)&rgb565[0][0]);

    for(int i = 0; i < SAMPLED_IMAGES; i++){

        // buffer captured during the previous iteration, processed in this one
        const uint32_t idxBuffer = i & 1;

        perf_start();
        // wait until the camera has finished writing the current buffer
        waitForNextImage();

        // let the camera fill the other buffer while this one is processed
        takeSingleImageNonBlocking((uint32_t)&rgb565[idxBuffer ^ 1][0]);

        vga[1] = swap_u32(camParams.nrOfLinesPerImage);
        vga[2] = swap_u32(2);
        vga[3] = swap_u32((uint32_t)&sobel[0]);

        // the D$ does not snoop the camera: drop stale data of the previous image
        dcache_flush();


        for (uint32_t line = 1; line < HEIGHT - 1; line++) {
            sobelFilterLine(rgb565[idxBuffer], line);
        }
        // write the last dirty lines back so that the VGA sees them
        dcache_flush();
        perf_stop();
        delay_blocking_usec(1);
        count_stats(&cache_opt_stats);
    }
    perf_print_stats("Total pipeline perf (Capture, single CI grayscale+sobel)", &cache_opt_stats);
    //soft_reset();
    return 0;
}

