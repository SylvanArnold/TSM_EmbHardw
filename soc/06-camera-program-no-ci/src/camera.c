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

#define SOBEL_THRESHOLD 128

// RGB565 -> 8-bit gray, fixed-point weights (x256)
static inline __attribute__((always_inline)) uint32_t rgb_to_grayscale(uint16_t rgb) {
    // extract RGB
    uint32_t red = ((rgb >> 11) & 0x1F);
    uint32_t green = ((rgb >> 5) & 0x3F);
    uint32_t blue = (rgb & 0x1F);

    // Compute grayscale
    return (red * 432 + green * 732 + blue * 152) >> 8;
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
        uint32_t in1 = swap_u32(src[2 * idx]);
        uint32_t in2 = swap_u32(src[2 * idx + 1]);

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

// compute sobel on a single line, needs the grayscale of line-1, line and line+1
static void sobelFilterLine(uint32_t line, uint32_t width, uint32_t threshold) {

    uint32_t* dst = (uint32_t*)sobel;

    // the first and last pixel of a line have no full 3x3 neighbourhood -> 0
    for (uint32_t pixel = 0; pixel < width; pixel += 4) {
        uint32_t r0 = (pixel > 0) ? sobelKernel(line, width, pixel) : 0;
        uint32_t r1 = sobelKernel(line, width, pixel + 1);
        uint32_t r2 = sobelKernel(line, width, pixel + 2);
        uint32_t r3 = (pixel + 4 < width) ? sobelKernel(line, width, pixel + 3) : 0;

        // big endian: the leftmost pixel is the most significant byte
        uint32_t packed = ((r0 > threshold) ? 0xFF000000 : 0) | ((r1 > threshold) ? 0x00FF0000 : 0) |
                          ((r2 > threshold) ? 0x0000FF00 : 0) | ((r3 > threshold) ? 0x000000FF : 0);

        dst[line * (width / 4) + pixel / 4] = packed;
    }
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
                    sobelFilterLine(line, WIDTH, SOBEL_THRESHOLD);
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
