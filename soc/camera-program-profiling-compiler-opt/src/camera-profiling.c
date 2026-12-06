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
#define PIXEL_AMOUNT (WIDTH * HEIGHT)
#define SAMPLED_IMAGES 10

volatile uint16_t rgb565[PIXEL_AMOUNT];
uint8_t grayscale[PIXEL_AMOUNT];
volatile uint8_t sobel[PIXEL_AMOUNT];

static inline __attribute__((always_inline)) uint32_t rgb_to_grayscale(uint16_t rgb) {
    // extract RGB
    uint32_t red = ((rgb >> 11) & 0x1F);
    uint32_t green = ((rgb >> 5) & 0x3F);
    uint32_t blue = (rgb & 0x1F);

    // Compute grayscale
    return (red * 432 + green * 732 + blue * 152) >> 8;
}


static void grayscaleFilter() {
    const int loop_end = PIXEL_AMOUNT>>2; // we compute grayscale for 4 pixel at each iteration
    const uint32_t* restrict src = (const uint32_t*)rgb565;
    uint32_t* restrict dst = (uint32_t*) grayscale;

    for (uint32_t idx = 0; idx < loop_end; idx++) {
            uint32_t in1 = swap_u32(src[2*idx]);
            uint32_t in2 = swap_u32(src[2*idx+1]);

            uint8_t gray1 = rgb_to_grayscale(in1 & 0xFFFF);
            uint8_t gray2 = rgb_to_grayscale(in1 >> 16);
            uint8_t gray3 = rgb_to_grayscale(in2 & 0xFFFF);
            uint8_t gray4 = rgb_to_grayscale(in2 >> 16);

            dst[idx] = (gray1 << 24) | (gray2 << 16) | (gray3 << 8) | gray4;
    }

}


// compute grayscale filter on a single line
// iterate 4 by 4 to be 32 bits aligned
static void grayscaleFilterLine(uint32_t line){

    const uint32_t* restrict src = (const uint32_t*)rgb565;
    uint32_t* restrict dst = (uint32_t*) grayscale;
    // idx counts 32-bit output words (4 pixels each)
    const uint32_t start = line * (WIDTH / 4);
    const uint32_t end = start + (WIDTH / 4);
    for(uint32_t idx = start; idx < end; idx++){
        uint32_t in1 = swap_u32(src[2*idx]);
        uint32_t in2 = swap_u32(src[2*idx+1]);

        uint8_t gray1 = rgb_to_grayscale(in1 & 0xFFFF);
        uint8_t gray2 = rgb_to_grayscale(in1 >> 16);
        uint8_t gray3 = rgb_to_grayscale(in2 & 0xFFFF);
        uint8_t gray4 = rgb_to_grayscale(in2 >> 16);

        dst[idx] = (gray1 << 24) | (gray2 << 16) | (gray3 << 8) | gray4;
    }
}

// always_inline: inlined at every call site, like a macro, but type-checked
static inline __attribute__((always_inline)) uint32_t sobelKernel(uint32_t line, uint32_t width, uint32_t pixel) {
    // clang-format off
    const int32_t gx_array[3][3] = {
        {-1, 0, 1},
        {-2, 0, 2},
        {-1, 0, 1}
    };
    const int32_t gy_array[3][3] = {
        {1, 2, 1},
        {0, 0, 0},
        {-1, -2, -1}
    };
    // clang-format on

    int32_t valueX = 0;
    int32_t valueY = 0;

#pragma GCC unroll 3 // fully unroll both 3x3 kernel loops
    for (int32_t dx = -1; dx < 2; dx++) {
#pragma GCC unroll 3
        for (int32_t dy = -1; dy < 2; dy++) {
            uint32_t index = ((line + ((uint32_t)dy)) * width) + ((uint32_t)dx) + pixel;
            int32_t gray = (int32_t)(grayscale[index]);
            valueX += gray * gx_array[dy + 1][dx + 1];
            valueY += gray * gy_array[dy + 1][dx + 1];
        }
    }

    int32_t result = (valueX < 0) ? -valueX : valueX;
    result += (valueY < 0) ? -valueY : valueY;

    return (uint32_t)result;
}

static void sobelFilter(uint32_t width, uint32_t height,
                        uint32_t threshold) {

    uint32_t *dst = (uint32_t *)sobel;

    for (uint32_t line = 1; line < height - 1; line++) {

        uint32_t pixel = 1;

        for (; pixel + 3 < width - 1; pixel += 4) {
            uint32_t r0 = sobelKernel(line, width, pixel);
            uint32_t r1 = sobelKernel(line, width, pixel + 1);
            uint32_t r2 = sobelKernel(line, width, pixel + 2);
            uint32_t r3 = sobelKernel(line, width, pixel + 3);

            uint32_t packed =
                ((r3 > threshold) ? 0xFF000000 : 0) |
                ((r2 > threshold) ? 0x00FF0000 : 0) |
                ((r1 > threshold) ? 0x0000FF00 : 0) |
                ((r0 > threshold) ? 0x000000FF : 0);

            dst[line * (width / 4) + pixel / 4] = packed;
        }
    }
}

// compute sobel on a single line, needs the grayscale of line-1, line and line+1
static void sobelFilterLine(uint32_t line, uint32_t width, uint32_t threshold) {

    uint32_t *dst = (uint32_t *)sobel;

    // the first and last pixel of a line have no full 3x3 neighbourhood -> 0
    for (uint32_t pixel = 0; pixel < width; pixel += 4) {
        uint32_t r0 = (pixel > 0) ? sobelKernel(line, width, pixel) : 0;
        uint32_t r1 = sobelKernel(line, width, pixel + 1);
        uint32_t r2 = sobelKernel(line, width, pixel + 2);
        uint32_t r3 = (pixel + 4 < width) ? sobelKernel(line, width, pixel + 3) : 0;

        // big endian: the leftmost pixel is the most significant byte
        uint32_t packed =
            ((r0 > threshold) ? 0xFF000000 : 0) |
            ((r1 > threshold) ? 0x00FF0000 : 0) |
            ((r2 > threshold) ? 0x0000FF00 : 0) |
            ((r3 > threshold) ? 0x000000FF : 0);

        dst[line * (width / 4) + pixel / 4] = packed;
    }
}


void cache_init(){
    icache_enable(0);
    dcache_enable(0);

    // the config fields are only taken when CACHE_FLUSH (bit 29) is 0
    icache_write_cfg(CACHE_SIZE_8K | CACHE_TWO_WAY | CACHE_REPLACE_LRU);
    dcache_write_cfg(CACHE_SIZE_4K | CACHE_FOUR_WAY | CACHE_REPLACE_LRU | CACHE_WRITE_BACK | CACHE_MESI | CACHE_SNARFING_ENABLE);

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

    printf("--- %s ---\n", name);
    printf("  cycles             : %llu\n", cycles);
    printf("  instructions       : %llu\n", instr);
    printf("  CPI                : %llu.%02llu\n", cpi / 100, cpi % 100);
    printf("  D$ accesses        : %llu\n", daccess);
    printf("  D$ misses          : %llu\n", dmiss);
    printf("  D$ miss rate       : %llu.%02llu %%\n", dmiss_rate / 100, dmiss_rate % 100);
    printf("  D$ stall cycles    : %llu (%llu.%02llu %% of cycles)\n", dstall,
           dstall_pct / 100, dstall_pct % 100);
    printf("  I$ misses          : %llu\n", imiss);
    perf_time_t t = perf_cycles_to_time(cycles);
    printf("%-32s : %02u:%02u:%02u.%03u\n", "execution time", t.h, t.m, t.s, t.ms);
}

// Average cycles per pixel of the complete processing (grayscale + sobel)
static void print_cycles_per_pixel(void) {
    /*
    uint64_t cycles = grayscale_stats.cycles / grayscale_stats.counts +
                      sobel_stats.cycles / sobel_stats.counts;
    */
    uint64_t cycles = cache_opt_stats.cycles / cache_opt_stats.counts;
    uint64_t cpp = (cycles * 100) / (PIXEL_AMOUNT); // x100

    printf("--- Total (grayscale + sobel) ---\n");
    printf("  cycles             : %llu\n", cycles);
    printf("  cycles/pixel       : %llu.%02llu\n", cpp / 100, cpp % 100);
    perf_time_t t = perf_cycles_to_time(cycles);
    printf("%-32s : %02u:%02u:%02u.%03u\n", "total execution time", t.h, t.m, t.s, t.ms);
}

int main() {

    printf("Starting camera software profiling program (cache optimisation)\n");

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

    perf_init();
    perf_setup_cache_counters();

    /*
    count_reset(&grayscale_stats);
    count_reset(&sobel_stats);
    */
    count_reset(&cache_opt_stats);

    for(int i = 0; i < SAMPLED_IMAGES; i++){

        // capture the camera image
        takeSingleImageBlocking((uint32_t)&rgb565[0]);

        vga[1] = swap_u32(camParams.nrOfLinesPerImage);
        vga[2] = swap_u32(2);
        vga[3] = swap_u32((uint32_t)&sobel[0]);

        /*
        // measure the grayscale conversion
        perf_start();
        grayscaleFilter();
        perf_stop();
        delay_blocking_usec(1);
        count_stats(&grayscale_stats);

        // measure the sobel filter (perf_start() resets the counters)
        perf_start();
        sobelFilter(camParams.nrOfPixelsPerLine, camParams.nrOfLinesPerImage, 128);
        perf_stop();
        delay_blocking_usec(1);
        count_stats(&sobel_stats);
        */

        // the D$ does not snoop the camera: drop stale data of the previous image
        dcache_flush();

        perf_start();
        grayscaleFilterLine(0);
        grayscaleFilterLine(1);
        for (uint32_t line = 1; line < HEIGHT - 1; line++) {
            grayscaleFilterLine(line + 1);
            sobelFilterLine(line, camParams.nrOfPixelsPerLine, 128);
        }
        // write the last dirty lines back so that the VGA sees them
        dcache_flush();
        perf_stop();
        delay_blocking_usec(1);
        count_stats(&cache_opt_stats);
    }
    /*
    perf_print_stats("Grayscale (average per image)", &grayscale_stats);
    perf_print_stats("Sobel (average per image)", &sobel_stats);
    */
    perf_print_stats("Optimised cache perf", &cache_opt_stats);
    print_cycles_per_pixel();
    soft_reset();
    return 0;
}

