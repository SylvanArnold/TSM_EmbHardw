# TSM-EmbHardw

**Author:** Sylvan Arnold

This repository contains my work for the sobel filter lab of the TSM Embedded Hardware course.

**Latest Code:** soc/07-camera-program-1-ci

## Repository structure

- [`docs/lab_report/lab_notes.md`](docs/lab_report/lab_notes.md): my lab notes, every test and measurement in chronological order
- [`docs/lab_report/results_summary.md`](docs/lab_report/results_summary.md): aggregated results, one table per TP with step/total gains
- [`soc/NN-*`](soc): programs, **numbered in implementation order** (`00` = provided baseline, highest = latest)
  - `*-camera-profiling-*`: profile and measure the optimisation solutions
  - `*-camera-program-*`: the real application, camera → grayscale/sobel → VGA, no measurement code

