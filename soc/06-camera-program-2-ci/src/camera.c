#include <ov7670.h>
#include <stdio.h>
#include <swap.h>
#include <switches.h>
#include <vga.h>

#include <cache.h>

#define WIDTH 640
#define HEIGHT 480
#define PIXEL_AMOUNT (WIDTH * HEIGHT)

volatile uint16_t rgb565[PIXEL_AMOUNT];
uint8_t grayscale[PIXEL_AMOUNT];
volatile uint8_t sobel[PIXEL_AMOUNT];

#define GRAYSCALE_CI "0x40"
#define SOBEL_CI "0x41"

#define SOBEL_RESET_FLAG (1u << 31)
#define SOBEL_RELOAD_FLAG (1u << 30)

// custom instruction: converts 4 RGB565 pixels (2 words) into 4 gray bytes
static inline uint32_t rgb565x4_to_gray(uint32_t a, uint32_t b) {
    uint32_t r;
    asm volatile("l.nios_rrr %[r],%[a],%[b]," GRAYSCALE_CI : [r] "=r"(r) : [a] "r"(a), [b] "r"(b));
    return r;
}

// back to IDLE
static inline void sobel_reset(void) {
    uint32_t r;
    asm volatile("l.nios_rrr %[r],%[a],%[b]," SOBEL_CI
                 : [r] "=r"(r)
                 : [a] "r"(SOBEL_RESET_FLAG), [b] "r"(0));
    (void)r;
}

// load the first two pixels lines
static inline void sobel_reload(uint32_t pixels_1, uint32_t pixels_2) {
    uint32_t r;
    asm volatile("l.nios_rrr %[r],%[a],%[b]," SOBEL_CI
                 : [r] "=r"(r)
                 : [a] "r"(SOBEL_RELOAD_FLAG | pixels_1), [b] "r"(pixels_2));
    (void)r;
}

// give the next pixel row, slide the window, return the result of the sobel
static inline uint32_t sobel_ci(uint32_t pixels) {
    uint32_t r;
    asm volatile("l.nios_rrr %[r],%[a],%[b]," SOBEL_CI
                 : [r] "=r"(r)
                 : [a] "r"(pixels), [b] "r"(0));
    return r;
}


// compute grayscale filter on a single line
// iterate 4 by 4 to be 32 bits aligned
static void grayscaleFilterLine(uint32_t line) {
    const uint32_t* restrict src = (const uint32_t*)rgb565;
    uint32_t* restrict dst = (uint32_t*)grayscale;
    // idx counts 32-bit output words (4 pixels each)
    const uint32_t start = line * (WIDTH / 4);
    const uint32_t end = start + (WIDTH / 4);
    for (uint32_t idx = start; idx < end; idx++) {
        // fetch the 4 pixels, no need of swapping as it is done in the CI directly
        uint32_t in1 = src[2 * idx];
        uint32_t in2 = src[2 * idx + 1];

        dst[idx] = rgb565x4_to_gray(in1, in2);
    }
}

// pack the column x of three lines into a CI operand
static inline uint32_t pixel_column(const uint8_t* top, const uint8_t* mid, const uint8_t* bot, uint32_t x) {
    return (uint32_t)top[x] | ((uint32_t)mid[x] << 8) | ((uint32_t)bot[x] << 16);
}

// feed the next column into the CI window, returns 0xFF/0x00 for the centre pixel x-1
#define SOBEL_COL(x) sobel_ci(pixel_column(top, mid, bot, (x)))

// compute sobel on a single line, needs the grayscale of the previous and next line.
// The CI keeps two columns; each call adds column x and returns the result of pixel x-1.
// width must be a multiple of 4 and >= 8. The first and last pixel of a line are 0.
static void sobelFilterLine(uint32_t line, uint32_t width) {

    uint32_t* dst = (uint32_t*)sobel + line * (width / 4);
    const uint8_t* top = &grayscale[(line - 1) * width];
    const uint8_t* mid = top + width;
    const uint8_t* bot = mid + width;

    // load columns 0 and 1
    sobel_reload(pixel_column(top, mid, bot, 0), pixel_column(top, mid, bot, 1));

    // first word: pixels 0..3, pixel 0 has no left neighbour
    uint32_t r1 = SOBEL_COL(2);
    uint32_t r2 = SOBEL_COL(3);
    uint32_t r3 = SOBEL_COL(4);
    dst[0] = (r1 << 16) | (r2 << 8) | r3;

    // middle pixels
    for (uint32_t x = 4; x < width - 4; x += 4) {
        uint32_t r0 = SOBEL_COL(x + 1);
        r1 = SOBEL_COL(x + 2);
        r2 = SOBEL_COL(x + 3);
        r3 = SOBEL_COL(x + 4);
        dst[x / 4] = (r0 << 24) | (r1 << 16) | (r2 << 8) | r3;
    }

    // last word:  the last pixel has no right neighbour
    uint32_t r0 = SOBEL_COL(width - 3);
    r1 = SOBEL_COL(width - 2);
    r2 = SOBEL_COL(width - 1);
    dst[width / 4 - 1] = (r0 << 24) | (r1 << 16) | (r2 << 8);
}


static void cache_init(void) {
    icache_enable(0);
    dcache_enable(0);

    // the config fields are only taken when CACHE_FLUSH (bit 29) is 0
    icache_write_cfg(CACHE_SIZE_8K | CACHE_TWO_WAY | CACHE_REPLACE_LRU);
    dcache_write_cfg(CACHE_SIZE_4K | CACHE_FOUR_WAY | CACHE_REPLACE_LRU | CACHE_WRITE_BACK | CACHE_MESI |
                     CACHE_SNARFING_ENABLE);

    icache_enable(1);
    dcache_enable(1);

    // the flush only runs on an enabled cache
    dcache_flush();
}

int main() {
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

    // put the sobel CI in a known state (IDLE)
    sobel_reset();

    while (1) {
        takeSingleImageBlocking((uint32_t)&rgb565[0]);

        switch ((*switches >> 24) & 0xf) {
            case 1: {
                vga[1] = swap_u32(camParams.nrOfLinesPerImage);
                vga[2] = swap_u32(2);
                vga[3] = swap_u32((uint32_t)&grayscale[0]);

                // the D$ does not snoop the camera: drop stale data of the previous image
                dcache_flush();
                for (uint32_t line = 0; line < HEIGHT; line++) {
                    grayscaleFilterLine(line);
                }
                // write the dirty lines back so that the VGA sees them
                dcache_flush();

                break;
            }
            case 3: {
                vga[1] = swap_u32(camParams.nrOfLinesPerImage);
                vga[2] = swap_u32(2);
                vga[3] = swap_u32((uint32_t)&sobel[0]);

                // the D$ does not snoop the camera: drop stale data of the previous image
                dcache_flush();
                // line-interleaved grayscale + sobel to keep the working set in the D$
                grayscaleFilterLine(0);
                grayscaleFilterLine(1);
                for (uint32_t line = 1; line < HEIGHT - 1; line++) {
                    grayscaleFilterLine(line + 1);
                    sobelFilterLine(line, WIDTH);
                }
                // write the last dirty lines back so that the VGA sees them
                dcache_flush();

                break;
            }
            default: {
                vga[1] = swap_u32((camParams.nrOfLinesPerImage >> 1) | 0x80000000);
                vga[2] = swap_u32(1);
                vga[3] = swap_u32((uint32_t)&rgb565[0]);

                break;
            }
        }
    }
}
