# ECE/CS 285 — Final Project

## Overview

This project extends the HW4 Kajiya path tracer with two features:

- Albedo and normal guides for OIDN animation denoising.
- Anisotropic GGX reflection for brushed metal (Extension 9, Size S).

## Build

C++17 and CMake are required. On macOS:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(sysctl -n hw.ncpu)
```

## Custom Scene

Render the brushed metal scene with the extension enabled:

```bash
./build/gauchoRT MyScene
```

Render with the extension disabled:

```bash
./build/gauchoRT MyScene 0
```

For a quick preview:

```bash
./build/gauchoRT MyScene --width 480 --height 270 --spp 16
```

### Scene Arguments

| Argument | Description | Default |
|---|---|---:|
| 0 | Enable anisotropic GGX | 1 |
| 1 | Roughness U | 0.18 |
| 2 | Roughness V | 0.55 |
| 3 | Two-panel comparison mode | 1 |

## Validation

- HW4 BSDF regression: 256/256 passed.
- CornellBox: RMSE 0.00001.
- VeachMIS: RMSE 0.00001.
- Isotropic equivalence: identical PFM files.
- Rotation test: approximately 90-degree highlight rotation.
- Anisotropic sampling and PDF consistency: passed.
- GGX distribution normalization: passed.
- Animated scene reference comparisons: 6/6 passed.

## Documentation

See the accompanying write-up for implementation details, mathematical validation, rendering comparisons, references, and the AI-use statement.