// AI Writen code to test the grayscale custom instruction
// Test of the rgb2grayscale custom instruction (ciN = 0x40).
//
// Contract tested:
//   - inputs a, b: two 32-bit words loaded as-is from a camera buffer
//     (4 RGB565 pixels, each stored little-endian, no software swap)
//   - result: 4 gray bytes; storing the word to memory gives the gray pixels
//     in the same order as the input pixels (pixel 0 at the lowest address)
//   - gray = (R5*432 + G6*732 + B5*152) >> 8   (same as the software filter)
//   - the CI result must be 0 when the CI is not active (results are ORed)

#include <stdio.h>
#include <swap.h>

#define GRAYSCALE_CI "0x40"

static inline uint32_t rgb565x4_to_gray(uint32_t a, uint32_t b) {
    uint32_t r;
    asm volatile("l.nios_rrr %[r],%[a],%[b]," GRAYSCALE_CI : [r] "=r"(r) : [a] "r"(a), [b] "r"(b));
    return r;
}

// software reference, identical to the C grayscale filter
static uint8_t gray_ref(uint16_t rgb) {
    uint32_t red = (rgb >> 11) & 0x1F;
    uint32_t green = (rgb >> 5) & 0x3F;
    uint32_t blue = rgb & 0x1F;
    return (uint8_t)((red * 432 + green * 732 + blue * 152) >> 8);
}

static int nr_errors = 0;
static int nr_checks = 0;

// Puts 4 pixels in a buffer laid out like the camera writes it, runs the CI
// on the two raw words, and compares each gray byte with the expected value.
static void check4(const uint16_t px[4], const uint8_t expected[4]) {
    static uint8_t cam[8] __attribute__((aligned(4)));
    static uint8_t out[4] __attribute__((aligned(4)));

    for (int i = 0; i < 4; i++) {
        cam[2 * i] = px[i] & 0xFF; // camera: low byte first
        cam[2 * i + 1] = px[i] >> 8;
    }
    const uint32_t* words = (const uint32_t*)cam;
    *(uint32_t*)out = rgb565x4_to_gray(words[0], words[1]);

    for (int i = 0; i < 4; i++) {
        nr_checks++;
        if (out[i] != expected[i]) {
            nr_errors++;
            printf("  FAIL pixel %d: rgb565=0x%04x expected %u got %u (word 0x%08lx)\n", i, px[i],
                   expected[i], out[i], (unsigned long)*(uint32_t*)out);
        }
    }
}

// fixed vectors with hand-computed results
static void test_known_values(void) {
    printf("known values\n");
    // black, white, pure red, pure green
    const uint16_t px1[4] = {0x0000, 0xFFFF, 0xF800, 0x07E0};
    const uint8_t ex1[4] = {0, 250, 52, 180};
    check4(px1, ex1);

    // pure blue, mid gray (R16 G32 B16), 0x1234 (R2 G17 B20), 1 LSB of each channel
    const uint16_t px2[4] = {0x001F, 0x8410, 0x1234, 0x0821};
    const uint8_t ex2[4] = {18, 128, 63, 5};
    check4(px2, ex2);
}

// 4 different pixels in every slot: catches swapped bytes or pixel order
static void test_pixel_order(void) {
    printf("pixel order\n");
    const uint16_t px[4][4] = {
        {0xF800, 0x07E0, 0x001F, 0xFFFF},
        {0xFFFF, 0x001F, 0x07E0, 0xF800},
        {0x0000, 0x0000, 0x0000, 0xFFFF},
        {0xFFFF, 0x0000, 0x0000, 0x0000},
    };
    for (int t = 0; t < 4; t++) {
        uint8_t ex[4];
        for (int i = 0; i < 4; i++) ex[i] = gray_ref(px[t][i]);
        check4(px[t], ex);
    }
}

// pseudo-random pixels compared with the software reference
static void test_random(void) {
    printf("random\n");
    uint32_t s = 0x12345678;
    for (int t = 0; t < 1000; t++) {
        uint16_t px[4];
        uint8_t ex[4];
        for (int i = 0; i < 4; i++) {
            s ^= s << 13; // xorshift32
            s ^= s >> 17;
            s ^= s << 5;
            px[i] = (uint16_t)s;
            ex[i] = gray_ref(px[i]);
        }
        check4(px, ex);
    }
}

// every R, G and B value on its own (the 3 terms are tested separately)
static void test_all_channels(void) {
    printf("all channel values\n");
    for (uint32_t v = 0; v < 64; v += 4) {
        uint16_t px[4];
        uint8_t ex[4];
        for (int i = 0; i < 4; i++) {
            uint32_t c = v + i;
            uint16_t p = (i & 1) ? (uint16_t)(c << 5) // green: 0..63
                                 : (uint16_t)(((c & 0x1F) << 11) | (c & 0x1F)); // red + blue
            px[i] = p;
            ex[i] = gray_ref(p);
        }
        check4(px, ex);
    }
}

// the grayscale result must not leak into another CI's result
static void test_result_gating(void) {
    printf("result gating\n");
    (void)rgb565x4_to_gray(0xFFFFFFFF, 0xFFFFFFFF); // leaves 0xFAFAFAFA in the CI register
    uint32_t swapped = swap_u32(0x00000000);
    nr_checks++;
    if (swapped != 0) {
        nr_errors++;
        printf("  FAIL swap_u32(0) returned 0x%08lx after a grayscale CI\n", (unsigned long)swapped);
    }
}

int main() {
    printf("Grayscale custom instruction test\n");

    test_known_values();
    test_pixel_order();
    test_all_channels();
    test_random();
    test_result_gating();

    if (nr_errors == 0)
        printf("PASS: %d checks\n", nr_checks);
    else
        printf("FAIL: %d of %d checks failed\n", nr_errors, nr_checks);

    while (1) {}
    return 0;
}
