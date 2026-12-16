# Optimisation results summary

Aggregated from [lab_notes.md](lab_notes.md). Image: 640×480 = 307 200 pixels, CPU @ 59.4 MHz.
Cycles/pixel (c/px) = (grayscale + sobel cycles) / 307 200, unless stated otherwise.
"Step gain" is relative to the previous row; "Total gain" is relative to the section baseline.

**Overall: 30 627 cycles/px → 17.41 cycles/px (~1760×), from ~0.006 to 11.1 images/s.**

## TP 1: software profiling and optimisation

| # | Step | Grayscale time | Sobel time | c/px | Step gain | Total gain | Size |
|---|------|---------------:|-----------:|-----:|----------:|-----------:|-----:|
| 0 | Baseline `-O0`, no code change | 14.572 s | 143.821 s | 30 627 | – | 1.00× | 97 K |
| 1a | `-O1` | 4.891 s | 39.006 s | 8 488 | 3.61× | 3.61× | 79 K |
| 1b | `-O2` | 4.892 s | 38.048 s | 8 303 | ≈ `-O1` | 3.69× | 80 K |
| 1c | `-O3` | 4.891 s | 12.213 s | 3 307 | 2.51× vs `-O2` | 9.26× | 82 K |
| 2a | `-O0` + manual unroll of sobel kernel inner loop | 14.572 s | 97.133 s | 21 600 | 1.42× | 1.42× | 98 K |
| 2b | + unroll sobel kernel outer loop | 14.571 s | 62.831 s | 14 966 | 1.44× | 2.05× | – |
| 2c | + partial unroll of grayscale/sobel loops (macros) | 10.767 s | 60.440 s | 13 769 | 1.09× | 2.22× | 98 K |
| 3a | + inline `sobelKernel` (macro) | 10.767 s | 45.534 s | 10 886 | 1.26× | 2.81× | 104 K |
| 3b | + inline grayscale/sobel filter functions | 10.767 s | 45.521 s | 10 884 | ≈ 1.00× | 2.81× | – |
| 4a | `-O3` + `#pragma GCC unroll` + `always_inline` | 4.046 s | 10.505 s | 2 814 | 3.87× | 10.88× | 85 K |
| 4b | + hoist `line*width`, 32-bit memory accesses in grayscale | 3.269 s | – | – | – | – | – |
| 4c | + simplified RGB→gray coefficients (no extra shifts) | 2.707 s | – | – | – | – | – |
| 4d | + 32-bit writes in sobel → **final manual version** | 2.707 s | 9.338 s | 2 329 | 1.21× vs 4a | 13.15× | 85 K |
| 5 | AI (Claude) optimised code | 2.423 s | 4.079 s | 1 257 | 1.85× | 24.36× | – |

Takeaways: `-O0`→`-O1` is the biggest compiler step, `-O2` adds almost nothing, `-O3` gives another 2.5× on the sobel loops. Sobel filter is the bottleneck throughout.

## TP 2: cache optimisation

Baseline = TP1 final code without caches (averaged over 10 images).

| # | Step | c/px | Step gain | Total gain | Notes |
|---|------|-----:|----------:|-----------:|-------|
| 0 | Baseline, no cache | 2 321.61 | – | 1.00× | CPI ≈ 32–36 |
| 1 | I$ 4 KB, 2-way, LRU | 401.12 | 5.79× | 5.79× | ~0 I$ misses; 2 KB also OK, 1 KB degrades |
| 2 | + D$ 8 KB, 4-way, LRU, write-back | 95.22 | 4.21× | 24.38× | Sobel D$ miss rate 0.64 % |
| – | D$ write-through (test) | worse | – | – | Rejected |
| – | D$ FIFO instead of LRU (test) | 95.35 | ≈ 1.00× | – | Sequential access → no difference |
| – | D$ 2-way instead of 4-way (test) | 97.68 | 0.97× | – | Slightly worse |
| 3 | Process image in 3-line chunks (gray stays in cache) | 98.15 | 0.97× | 23.65× | No gain; I$ misses rise to 12 404 |
| 4 | + I$ increased to 8 KB | 96.53 | 1.02× | 24.05× | I$ misses down to 1 934 |
| 5 | + remove `volatile` on grayscale buffer | 78.22 | 1.23× | 29.68× | 0.404 s per image |

Final settings: I$ 8 KB 2-way LRU; D$ 4-way LRU write-back with MESI + snarfing.

## TP 3: custom instructions and memory

| # | Step | c/px | Step gain | Images/s | Notes |
|---|------|-----:|----------:|---------:|-------|
| 0 | Baseline = TP2 final (gray + sobel) | 78.22 | – | – | |
| 1 | Grayscale CI (4 px per instruction, shift/add constants, built-in byte swap) | 62.36 | 1.25× | – | Sobel is now the bottleneck |
| 2 | + stateful pipelined Sobel CI (3-pixel sliding window) | 35.20 | 1.77× | – | D$ stalls rise to 59 % |
| 3 | Full pipeline incl. blocking capture (new reference) | 51.27 | – | 3.77 | Capture now counted |
| 4 | Non-blocking capture (double RGB565 buffer) | 38.53 | 1.33× | 5.02 | |
| 5 | Single CI grayscale + sobel (2-cycle instruction) | 28.15 | 1.37× | 6.86 | Memory-bound: 60 % D$ stalls |
| 6 | + scratchpad memory + DMA prefetch | **17.41** | 1.62× | **11.10** | D$ stalls down to 22 %, CPI 1.43 |

Total gain over TP3 (steps 3 → 6, full pipeline): 51.27 → 17.41 c/px, **2.94×**.

Next ideas (not implemented yet): pipeline grayscale + sobel inside the CI for 1 cycle/pixel throughput; process two kernels in parallel.
