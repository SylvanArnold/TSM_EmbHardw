# What are compiler optimization levels doing?

The compiler can rewrite the program however it likes, as long as the
observable result stays the same (the *as-if* rule). It gains performance in
three ways: **execute fewer instructions**, **use cheaper instructions**, and
**keep the CPU busy** (fewer memory accesses, fewer pipeline stalls).


| Strategy                         | What it does                                                                            | Gain                                              |
| -------------------------------- | --------------------------------------------------------------------------------------- | ------------------------------------------------- |
| Constant folding / propagation   | Computes`3 * 4` or known values at compile time                                         | Fewer instructions at run time                    |
| Dead code elimination            | Removes code whose result is never used or never reached                                | Smaller, faster code                              |
| Common subexpression elimination | Computes`a * b` once when it appears several times                                      | Fewer instructions                                |
| Register allocation              | Keeps variables in registers instead of on the stack                                    | Fewer memory loads/stores                         |
| Strength reduction               | Replaces costly ops by cheap ones (`x * 8` → `x << 3`, multiply in a loop → addition) | Cheaper instructions                              |
| Loop-invariant code motion       | Moves a computation that doesn't change out of the loop                                 | Done once instead of N times                      |
| Function inlining                | Pastes the body of a small function at the call site                                    | No call/return overhead, opens more optimizations |
| Loop unrolling                   | Repeats the loop body several times per iteration                                       | Fewer branches and counter updates                |
| Vectorization (SIMD)             | Processes several array elements with one instruction                                   | Up to 4–16× on data loops                       |
| Instruction scheduling           | Reorders instructions so the pipeline doesn't wait on results                           | Fewer stalls                                      |

What each GCC level roughly turns on:


| Level | Strategies                                                                                 | Trade-off                          |
| ----- | ------------------------------------------------------------------------------------------ | ---------------------------------- |
| `-O0` | None: each line maps to code, every variable lives in memory                               | Easy to debug, slow                |
| `-O1` | Constant folding, dead code, register allocation, simple CSE                               | Quick to compile, big gain already |
| `-O2` | `-O1` + scheduling, inlining of small functions, strength reduction, loop-invariant motion | Usual release default              |
| `-O3` | `-O2` + aggressive inlining, loop unrolling, vectorization                                 | Fastest on loops, larger binary    |
| `-Os` | `-O2` minus what grows the code                                                            | Small binary (flash-limited MCUs)  |

!!! warning
With optimizations on, variables may "disappear" in the debugger and code
that relies on undefined behaviour (or a missing `volatile` on a hardware
register) can break. Read registers through `volatile` pointers.

# TP 1: software profiling and optimization

Baseline: o0 optimisation without any code changes:

File size: 97K

```
Image Capture cycles             [08] : 4381432 cycles
Image Capture time               [08] : 00:00:00.073
Grayscale cycles                 [08] : 865610713 cycles
Grayscale time                   [08] : 00:00:14.572
Sobel filter cycles              [08] : 8542993150 cycles
Sobel filter time                [08] : 00:02:23.821
Single sobel kernel cycles       [08] : 26410 cycles
Sobel kernel time                [08] : 00:00:00.000
```

## Compiler optimizations tests

I followed the lab instructions and I've set the three different optimization levels and ran the program:

O1:

File size: 79k

```
Image Capture cycles             [08] : 4691565 cycles
Image Capture time               [08] : 00:00:00.078
Grayscale cycles                 [08] : 290554429 cycles
Grayscale time                   [08] : 00:00:04.891
Sobel filter cycles              [08] : 2316978406 cycles
Sobel filter time                [08] : 00:00:39.006
Single sobel kernel cycles       [08] : 6005 cycles
Sobel kernel time                [08] : 00:00:00.000
```

O2:

File size: 80k

```
Image Capture cycles             [08] : 4728508 cycles
Image Capture time               [08] : 00:00:00.079
Grayscale cycles                 [08] : 290603989 cycles
Grayscale time                   [08] : 00:00:04.892
Sobel filter cycles              [08] : 2260046307 cycles
Sobel filter time                [08] : 00:00:38.048
Single sobel kernel cycles       [08] : 5922 cycles
Sobel kernel time                [08] : 00:00:00.000
``` 

O3:

File size: file size: 82k

```
mage Capture cycles             [08] : 4731173 cycles
Image Capture time               [08] : 00:00:00.079
Grayscale cycles                 [08] : 290529204 cycles
Grayscale time                   [08] : 00:00:04.891
Sobel filter cycles              [08] : 725446595 cycles
Sobel filter time                [08] : 00:00:12.213
Single sobel kernel cycles       [08] : 2075 cycles
Sobel kernel time                [08] : 00:00:00.000
```

> conclusion: there is not a lot of difference between O1 and O2, o0 to O1 is a big gain, and O3 is a big gain over O2. We see a big size gain from O0 to O1 (we gain size and perf)

The bottleneck is the sobel filter/kernel operation.

## loop unrolling tests

Compiler flag stay to o0.

Started with unrolling the sobel kernel innerloop:

I used the `#pragma GCC unroll 4` flag. It didn't worded because the cflag set to o0 disable all optimizations so I had to unroll by hand.

File size: 98K

```
mage Capture cycles             [08] : 4381089 cycles
Image Capture time               [08] : 00:00:00.073
Grayscale cycles                 [08] : 865632679 cycles
Grayscale time                   [08] : 00:00:14.572
Sobel filter cycles              [08] : 5769744035 cycles
Sobel filter time                [08] : 00:01:37.133
Single sobel kernel cycles       [08] : 15051 cycles
Sobel kernel time                [08] : 00:00:00.000
```

We see an improvement.

Then unrolled the sobel kernel outerloop:

```
mage Capture cycles             [08] : 4381435 cycles
Image Capture time               [08] : 00:00:00.073
Grayscale cycles                 [08] : 865550388 cycles
Grayscale time                   [08] : 00:00:14.571
Sobel filter cycles              [08] : 3732139727 cycles
Sobel filter time                [08] : 00:01:02.831
Single sobel kernel cycles       [08] : 9461 cycles
Sobel kernel time                [08] : 00:00:00.000
```

Finally partially unroll the loops in grayscaleFilter and sobelFilter (I used macros to keep the code clean):

File size: 98k

```
Image Capture cycles             [08] : 4380673 cycles
Image Capture time               [08] : 00:00:00.073
Grayscale cycles                 [08] : 639603330 cycles
Grayscale time                   [08] : 00:00:10.767
Sobel filter cycles              [08] : 3590157507 cycles
Sobel filter time                [08] : 00:00:60.440
Single sobel kernel cycles       [08] : 9487 cycles
Sobel kernel time                [08] : 00:00:00.000
```

## Inlining tests

With the compiler flag still set to o0 for whole test and while keeping the unrolling.

Eliminate the function calls to sobelKernel by inlining the function directly: I replaced the function by a macro:

File size: 104k

```
Image Capture cycles             [08] : 4380938 cycles
Image Capture time               [08] : 00:00:00.073
Grayscale cycles                 [08] : 639609821 cycles
Grayscale time                   [08] : 00:00:10.767
Sobel filter cycles              [08] : 2704720685 cycles
Sobel filter time                [08] : 00:00:45.534
Single sobel kernel cycles       [08] : 9425 cycles
Sobel kernel time                [08] : 00:00:00.000
```

> Inlining is a big gain


Do the same with grayscaleFilter and sobelFilter:

```
Image Capture cycles             [08] : 4380346 cycles
Image Capture time               [08] : 00:00:00.073
Grayscale cycles                 [08] : 639610100 cycles
Grayscale time                   [08] : 00:00:10.767
Sobel filter cycles              [08] : 2704001001 cycles
Sobel filter time                [08] : 00:00:45.521
Single sobel kernel cycles       [08] : 6982 cycles
Sobel kernel time                [08] : 00:00:00.000
```

We only gain a little bit more cycles but it will make more sense with an image stream.


## Further optimizations

I used compiler macros (much cleaner) and I set the compiler flag to O3.

Macro to unrol: #pragma GCC unroll 3
Macro to inline: #define INLINE static inline __attribute__((always_inline))

File size: 85K

```
Image Capture cycles             [08] : 4730985 cycles
Image Capture time               [08] : 00:00:00.079
Grayscale cycles                 [08] : 240331179 cycles
Grayscale time                   [08] : 00:00:04.046
Sobel filter cycles              [08] : 624044944 cycles
Sobel filter time                [08] : 00:00:10.505
Single sobel kernel cycles       [08] : 2460 cycles
```

**I found further optimisations**: 

In grayscaleFilter we compute line*width on each iteration instead of computing max pixels once as a constant (since we don't change the image resolution). Also we perform 16 bit and 8 bit memory read and writes instead of 32 bit, we loose time on memory bus read:

```
Grayscale time                   [08] : 00:00:03.269
```

I gained one second on the grayscale filter.

But I can go further by optimising this code:

```c
    // extract RGB
    uint32_t red = ((rgb >> 11) & 0x1F) << 3;
    uint32_t green = ((rgb >> 5) & 0x3F) << 2;
    uint32_t blue = (rgb & 0x1F) << 3;

    // Compute grayscale
    return ((red * 54 + green * 183 + blue * 19) >> 8);
```

=> remove the useless bit shifts and simply adjust the multiply coefficients to match the 8 bit range:

```c
    // extract RGB
    uint32_t red = (rgb >> 11) & 0x1F;
    uint32_t green = (rgb >> 5) & 0x3F;
    uint32_t blue = rgb & 0x1F;

    // Compute grayscale
    return (red * 432 + green * 732 + blue * 152) >> 8;
```

And now I gained:

```
Grayscale time                   [08] : 00:00:02.707
```

I also did 32 bit writes for sobel filter and it gave a small gain:

```
Sobel filter time                [08] : 00:00:09.280
```

=> that's it for me, it is complicated to go further without too much complexity.

** Final perf** :

```
Image Capture cycles             [08] : 4730881 cycles
Image Capture time               [08] : 00:00:00.079
Grayscale cycles                 [08] : 160800826 cycles
Grayscale time                   [08] : 00:00:02.707
Sobel filter cycles              [08] : 554724600 cycles
Sobel filter time                [08] : 00:00:09.338
Single sobel kernel cycles       [08] : 2439 cycles
Single sobel kernel result     : 8
```

File size: 85K

## AI optimization results

I asked Claude to optimise the code even further:

```
Image Capture cycles             [08] : 4742738 cycles
Image Capture time               [08] : 00:00:00.079
Grayscale cycles                 [08] : 143981145 cycles
Grayscale time                   [08] : 00:00:02.423
Sobel filter cycles              [08] : 242301505 cycles
Sobel filter time                [08] : 00:00:04.079
Single sobel kernel cycles       [08] : 1578 cycles
```

> AI is wild...

# TP 2: cache optimization

I choose to take 10 samples measurements and average the results to have a more accurate result.

The current cache has 32 bytes lines: so one miss will load 32 bytes of data in the cache.

Baseline:

```
--- Grayscale (average per image) ---
  cycles             : 158399720
  instructions       : 4915205
  CPI                : 32.22
execution time                   : 00:00:02.666
--- Sobel (average per image) ---
  cycles             : 554799228
  instructions       : 15364475
  CPI                : 36.11
execution time                   : 00:00:09.340
--- Total (grayscale + sobel) ---
  cycles             : 713198948
  cycles/pixel       : 2321.61
```


## Analysis

Camera is using dma to write the image in memory, so cache is not used at all.

Since pixels are aligned in memory, cache could make sense. 

## 1 Instruction Cache

For instruction cache, the cache size must be at least as big as the biggest loop instructions size to avoid cache misses. 

4kB two way instruction cache:

```
-- Grayscale (average per image) ---
  cycles             : 12950341
  instructions       : 4915204
  CPI                : 2.63
  I$ misses          : 0
execution time                   : 00:00:00.218
--- Sobel (average per image) ---
  cycles             : 110276561
  instructions       : 15400224
  CPI                : 7.16
  I$ misses          : 19
execution time                   : 00:00:01.856
--- Total (grayscale + sobel) ---
  cycles             : 123226902
  cycles/pixel       : 401.12
```

Deduction: the code is small enough to fit in a 4kB instruction cache because almost no instruction cache misses are seen. Cache replacement strategy don't matter here.

I tested a 2kB cache and performance is very similar (just a little few more $I misses). I tested 1kB cache and had 988 $I misses on the sobel, we start loosing perf. So a 2kB cache is enough but I stick to 4kb to be safe. 

I tested a 4 way cache and it gave a bit more Imisses but the performance is very similar. So a 2 way cache is enough.

I stick to: CACHE_SIZE_4K | CACHE_TWO_WAY | CACHE_REPLACE_LRU

# 2 Data Cache

One image = 640*480 = 307200 pixels

rgb565 image = 614400 bytes = 600kB
grayscale image = 307200 bytes = 300kB
sobel output image = 307200 bytes = 300kB

If we process entire image in one loop we need a 1.2MB data cache to be optimal. But we can process the image in smaller chunks to fit in a smaller cache.

Camera -> DMA -> memory -> grayscale -> sobel -> memory

Grayscale only read each pixel once and write it once, we can still gain time because cache will load all nearby pixels on first read operations

Ideally grayscale image should stay in cache to be directly available to sobel filter.



Initial settings: CACHE_SIZE_8K | CACHE_FOUR_WAY | CACHE_REPLACE_LRU | CACHE_WRITE_BACK 

```
--- Grayscale (average per image) ---
  cycles             : 8524517
  instructions       : 4915204
  CPI                : 1.73
  D$ accesses        : 230400
  D$ misses          : 28801
  D$ miss rate       : 12.50 %
  D$ stall cycles    : 3532446 (41.43 % of cycles)
  I$ misses          : 0
execution time                   : 00:00:00.143
--- Sobel (average per image) ---
  cycles             : 20728042
  instructions       : 15321329
  CPI                : 1.35
  D$ accesses        : 2971278
  D$ misses          : 19169
  D$ miss rate       : 0.64 %
  D$ stall cycles    : 4445637 (21.44 % of cycles)
  I$ misses          : 19
execution time                   : 00:00:00.348
--- Total (grayscale + sobel) ---
  cycles             : 29252559
  cycles/pixel       : 95.22
total execution time             : 00:00:00.492
```

Deduction: data cache is very effective, the biggest gain is on the sobel filter. We don't see a lot of $D miss rate on the sobel filter probably because it iterates over the same pixels.

The grayscale filter has a higher miss rate because it reads/write memory directly and don't iterate over the same pixels, the gain is from the fact that the cache loads nearby pixels on R/W operations. So cache size don't seem to matter much for the grayscale filter since it is not iterating over the same pixels.

With write through:

![write throug](image.png)

Perf decreases a lot as expected

Tested with FIFO replacement strategy:

```
--- Grayscale (average per image) ---
  cycles             : 8557602
  instructions       : 4915204
  CPI                : 1.74
  D$ accesses        : 230400
  D$ misses          : 28801
  D$ miss rate       : 12.50 %
  D$ stall cycles    : 3565562 (41.66 % of cycles)
  I$ misses          : 0
execution time                   : 00:00:00.144
--- Sobel (average per image) ---
  cycles             : 20736375
  instructions       : 15357558
  CPI                : 1.35
  D$ accesses        : 2971278
  D$ misses          : 19319
  D$ miss rate       : 0.65 %
  D$ stall cycles    : 4453702 (21.47 % of cycles)
  I$ misses          : 19
execution time                   : 00:00:00.349
--- Total (grayscale + sobel) ---
  cycles             : 29293977
  cycles/pixel       : 95.35
total execution time             : 00:00:00.493
```

LRU and FIFO perform almost the same because both filters access memory in order, and Sobel's working data (about 2.5 kB) fits in the 8 kB cache

I tested two way cache: 

```
--- Grayscale (average per image) ---
  cycles             : 8514236
  instructions       : 4915204
  CPI                : 1.73
  D$ accesses        : 230400
  D$ misses          : 28801
  D$ miss rate       : 12.50 %
  D$ stall cycles    : 3522163 (41.36 % of cycles)
  I$ misses          : 0
execution time                   : 00:00:00.143
--- Sobel (average per image) ---
  cycles             : 21493181
  instructions       : 15436407
  CPI                : 1.39
  D$ accesses        : 2971278
  D$ misses          : 33690
  D$ miss rate       : 1.13 %
  D$ stall cycles    : 5279920 (24.56 % of cycles)
  I$ misses          : 19
execution time                   : 00:00:00.361
--- Total (grayscale + sobel) ---
  cycles             : 30007417
  cycles/pixel       : 97.68
total execution time             : 00:00:00.505
```

=> perf decreased, ...CLAUDE NOTZICED A BUG IN THE FOUR WAY CACHE IMPLEMENTATION...

We see huge stall cycles despite low miss rate. One potential cause is the write back strategy: the cache has to write back dirty lines to memory which can take a lot of hidden time.

The last waste is that grayscale is written out to SDRAM, then read back for Sobel. The cache holds 8 KB max and the grayscale image is 300 KB...

Processing image line by line would resolve it:

- the sobel filter need 3 lines at a time, so we can process in 3 lines chunks. It will only require 640*3 bytes to store the grayscale image in cache. 

The result of this optimization:

```
--- Optimised cache perf ---
  cycles             : 30152366
  instructions       : 20954544
  CPI                : 1.43
  D$ accesses        : 3139990
  D$ misses          : 38365
  D$ miss rate       : 1.22 %
  D$ stall cycles    : 7547820 (25.03 % of cycles)
  I$ misses          : 12404
execution time                   : 00:00:00.507
--- Total (grayscale + sobel) ---
  cycles             : 30152366
  cycles/pixel       : 98.15
total execution time             : 00:00:00.507
Program finished, resetting CPU
```

=> no improvements... But I see that $Imisses have increased since last test so maybe re switch to a 8kB I cache will help:

```
--- Optimised cache perf ---
  cycles             : 29655542
  instructions       : 20958815
  CPI                : 1.41
  D$ accesses        : 3139990
  D$ misses          : 38365
  D$ miss rate       : 1.22 %
  D$ stall cycles    : 7558834 (25.48 % of cycles)
  I$ misses          : 1934
execution time                   : 00:00:00.499
--- Total (grayscale + sobel) ---
  cycles             : 29655542
  cycles/pixel       : 96.53
total execution time             : 00:00:00.499
Program finished, resetting CPU
```

Now we have far less $Imisses and a small gain in perf.

A last improvement is removing the volatile keyword on the grayscale array (not the other ones because they are used by camera loader and vga screen), this is not a cache optimization but it will gain us time:


```
--- Optimised cache perf ---
  cycles             : 24030050
  instructions       : 15765051
  CPI                : 1.52
  D$ accesses        : 1610390
  D$ misses          : 38364
  D$ miss rate       : 2.38 %
  D$ stall cycles    : 6858613 (28.54 % of cycles)
  I$ misses          : 1639
execution time                   : 00:00:00.404
--- Total (grayscale + sobel) ---
  cycles             : 24030050
  cycles/pixel       : 78.22
total execution time             : 00:00:00.404
```

=> now I am at 78 cycles/pixel, which is a HUGE gain over the baseline. I am happy with this result.

FINAL CACHE SETTINGS:

icache_write_cfg(CACHE_SIZE_8K | CACHE_TWO_WAY | CACHE_REPLACE_LRU);
dcache_write_cfg(CACHE_SIZE_4K | CACHE_FOUR_WAY | CACHE_REPLACE_LRU | CACHE_WRITE_BACK | CACHE_MESI | CACHE_SNARFING_ENABLE);

# 3 Custom instructions

## Grayscale filter

the original function: 

```c
static inline __attribute__((always_inline)) uint32_t rgb_to_grayscale(uint16_t rgb) {
    // extract RGB
    uint32_t red = ((rgb >> 11) & 0x1F);
    uint32_t green = ((rgb >> 5) & 0x3F);
    uint32_t blue = (rgb & 0x1F);

    // Compute grayscale
    return (red * 432 + green * 732 + blue * 152) >> 8;
}

- R,G,B extraction is simply wiring
- red, green and blue multiplications can be simplified with wiring, additions and substractions operations:

*432 = *512 - *64 - *16
*732 = *512 + *256 - *32 - *4
*152 = *128 + *16 + *8
```

for the *732 we can remove the -*4 to save one substraction, because error is acceptable for a grayscale conversion

Since the rgb pixel is encoded on 16 bits I can compute four pixels at once in a single instruction (two per A,B input) and return the 4 8bit grayscale pixels in a single 32 bit output.

=> I also did a zero cost swapping directly in the custom instruction to avoid calling a swap instruction before the custom instruction.

Everything could be done in a single cylce instruction with `wires` combinational logic.

Result with the grayscale custom instruction:

```
--- Optimised cache perf ---
  cycles             : 19157176
  instructions       : 11358392
  CPI                : 1.68
  D$ accesses        : 1609431
  D$ misses          : 42802
  D$ miss rate       : 2.65 %
  D$ stall cycles    : 6388785 (33.34 % of cycles)
  I$ misses          : 7
execution time                   : 00:00:00.322
--- Total (grayscale + sobel) ---
  cycles             : 19157176
  cycles/pixel       : 62.36
total execution time             : 00:00:00.322
```

I only gained 16 cycles/pixels.... because the bottleneck is now the sobel filter. Grayscale alone only take 0.062s per image.

## Sobel filter

The idea is to create a sateful ci that will compute the sobel filter in a pipelined way with a sliding widow of 3 pixels. The program will feed 3 pixels at a time and the ci will output the computed sobel pixel.

Complex to implement but the result is good:

```
--- Optimised cache perf ---
  cycles             : 10816396
  instructions       : 4284023
  CPI                : 2.52
  D$ accesses        : 1224644
  D$ misses          : 42328
  D$ miss rate       : 3.45 %
  D$ stall cycles    : 6380413 (58.98 % of cycles)
  I$ misses          : 2
execution time                   : 00:00:00.182
--- Total (grayscale + sobel) ---
  cycles             : 10816396
  cycles/pixel       : 35.20
total execution time             : 00:00:00.182
```

Around 4-5 frame per second. We see an increase in stall cycles because the cpu is more and more waiting on memory and less computing.

## Non blocking image capture

currently the code is only capturing next image after the sobel filter is done... we can go faster by capturing the next image while processing the current one. 

Current perf of the whole pipeline (with blocking capture):

```
--- Total pipeline perf (Capture,grayscale,sobel) ---
  cycles             : 15752135
  cycles/pixel       : 51.27
  instructions       : 7587611
  CPI                : 2.07
  D$ accesses        : 1224648
  D$ misses          : 42326
  D$ miss rate       : 3.45 %
  D$ stall cycles    : 6360783 (40.38 % of cycles)
  I$ misses          : 2
  CPU frequency      : 59400 kHz
  execution time     : 265.187 ms
  images/second      : 3.77
```

I changed the code to capture the next image while processing the current one. I did this with two buffers for the rgb565 image: one to capture the next image and one to process the current one, we switch buffers after each new capture:


```
--- Total pipeline perf (Capture,grayscale,sobel) ---
  cycles             : 11836571
  cycles/pixel       : 38.53
  CPU frequency      : 59400 kHz
  execution time     : 199.268 ms
  images/second      : 5.02
```

I gained some efficiency. Now the bottleneck is that I have two instructions: one for grayscale and one for sobel. So a lot of the work is moving data between registers and memory. we see it by the stall cycles which are around 40%.

## Single CI instruction

Now grayscale and sobel are merged in a single instruction. Unfortunately, it made the critical path longer than the clock period so I had to make a two cycle instruction for the sobel part.

The performance:

```
--- Total pipeline perf (Capture, single CI grayscale+sobel) ---
  cycles             : 8649561
  cycles/pixel       : 28.15
  instructions       : 3009005
  CPI                : 2.87
  D$ accesses        : 994245
  D$ misses          : 28763
  D$ miss rate       : 2.89 %
  D$ stall cycles    : 5207649 (60.20 % of cycles)
  I$ misses          : 1
  CPU frequency      : 59400 kHz
  execution time     : 145.615 ms
  images/second      : 6.86
```

We gained a bit of performance, now we see that the bottleneck is the memory access.

## Further improvements

- Use scratchpad memory and dma to preload the data in parallel of processing. => addresses the memory bottleneck:

```
--- Total pipeline perf (Capture, single CI + SPM/DMA) ---
  cycles             : 5349883
  cycles/pixel       : 17.41
  instructions       : 3726978
  CPI                : 1.43
  D$ accesses        : 9593
  D$ misses          : 0
  D$ miss rate       : 0.00 %
  D$ stall cycles    : 1188882 (22.22 % of cycles)
  I$ misses          : 11
  DMA busy polls     : 0 (status reads while waiting for the DMA)
  CPU frequency      : 59400 kHz
  execution time     : 90.065 ms
  images/second      : 11.10
```
!!!!MAGIC!!!!

For the ci: pipeline grayscale + sobel to have a throughput of one cylce/pixel instead of 2
- process two kernels in parallel

