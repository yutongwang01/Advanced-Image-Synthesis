# ECE/CS 285 — HW4

This C++ project extends the HW3 **Cook distributed ray tracer** into the HW4 **Kajiya path tracer**. The original Whitted and Cook integrators remain selectable in the same executable, `gauchoRT`. Kajiya traces multi-bounce light transport using BSDF sampling, next-event estimation and multiple importance sampling (MIS).

## Platform and dependencies

- **Tested platform:** macOS on Apple Silicon, using 10 renderer worker threads.
- **Build:** CMake and a C++17 compiler (AppleClang).
- **Python tools:** Python 3 with NumPy, Pillow and Matplotlib; SciPy for chi-square p-values when available.
- **Video generation:** FFmpeg.

Run the commands below from the project root (`KajiyaPathTracer/`), alongside `src/`, `scenes/`, `models/`, `textures/` and `renders/`. The course assets and reference images must be available locally for rendering and comparison.

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(sysctl -n hw.ncpu)
```

The executable is `./build/gauchoRT`. With `RT_HOMEWORK` set to `4` in `src/options.h`, Kajiya is the default integrator. The earlier integrators can be selected explicitly using `--integrator whitted` or `--integrator cook`.

## Running scenes

```bash
# HW2 (Whitted)
./build/gauchoRT Spheres --integrator whitted

# HW3 (Cook)
./build/gauchoRT CornellBox --integrator cook
./build/gauchoRT SphereLightInside --integrator cook --pfm

# HW4 (Kajiya)
./build/gauchoRT CornellBox
./build/gauchoRT Furnace
./build/gauchoRT JunkShop --progress

# HW4 scene tiers
./build/gauchoRT test
./build/gauchoRT compare
./build/gauchoRT hero --progress
```

The default output directories are `renders/1_Whitted/`, `renders/2_Cook/` and `renders/3_Kajiya/`, respectively. The tier selectors use the active integrator's scene selection rules. A scene can also be rendered individually by name.

Useful options:

| Option | Meaning |
|---|---|
| `--integrator whitted\|cook\|kajiya` | Select the integrator |
| `--width W --height H` | Override image resolution |
| `--spp N` | Override samples per pixel |
| `--sampler independent\|stratified\|halton` | Select the sampling sequence |
| `--seed S` | Set the sampler seed |
| `--lens R` | Override thin-lens aperture radius |
| `--max-depth N` | Override the maximum path depth |
| `--ISstrategy mis\|light\|bsdf` | Select Kajiya's importance sampling strategy (default: MIS) |
| `--env-sampling importance\|uniform` | Select Kajiya's environment-light sampling strategy (default: importance) |
| `--light-samples N` | Set Cook's number of samples per area or environment light |
| `--threads N` | Set the number of worker threads |
| `--bvh sah\|midpoint`, `--no-accel` | Select acceleration or brute-force traversal |
| `--time-limit S`, `--progress` | Limit render time or print progress |
| `--out PATH`, `--pfm` | Override output path or additionally save linear PFM data |
| `--aov NAME`, `--trace X Y` | Generate debug output or trace a pixel |
| `--bsdftest [N]` | Run BSDF validation (default: 400,000 samples per row) |

## HW2 and HW3 — Existing renderer

The earlier renderer provides sphere and triangle intersection, Whitted reflection and refraction, surface and cutout shaders, texture mapping, BVH acceleration, and multi-threaded rendering. The Cook integrator adds stochastic camera and thin-lens sampling, independent/stratified/scrambled Halton samplers, area lights, environment importance sampling, glossy reflection, transmission and ambient occlusion.

## HW4 — Kajiya path tracer

- **BSDFs:** Lambertian diffuse, coated diffuse, GGX microfacet reflection, smooth mirror and dielectric scattering, and partially transmissive materials.
- **GGX sampling:** GGX distribution and masking functions, with visible-normal sampling (VNDF).
- **Rough transmission:** integration of the supplied `RoughDielectric` implementation for frosted glass using the BSDF frame and GGX functions.
- **Path integration:** iterative multi-bounce paths, throughput updates, emission accumulation, maximum path depth and Russian roulette.
- **Direct lighting:** one-light next-event estimation, including mesh and sphere emitters and delta lights, with shadow-ray visibility.
- **MIS:** power-heuristic weighting of light and BSDF samples, with separate light-only and BSDF-only modes for comparison.
- **Environment lighting:** environment-map importance sampling, uniform-sphere sampling and constant-background lighting.
- **Normal mapping:** integration of the supplied `triangleTangents()` helper to populate the shader context at triangle hits.
- **Reproducibility:** fixed sampler dimensions and consistent light-list ordering for reference-image comparisons.

## Verification

```bash
# BSDF tests
./build/gauchoRT --bsdftest | tee bsdf-test.txt

# GGX visible-normal sampling test
python tools/warptest.py ggx 0.25

# Required Kajiya renders and sampling variants
./build/gauchoRT test
./build/gauchoRT compare
./build/gauchoRT VeachMIS --ISstrategy light
./build/gauchoRT VeachMIS --ISstrategy bsdf
./build/gauchoRT EnvLit --env-sampling uniform
./build/gauchoRT hero --progress

# Final reference comparison and completeness check
python tools/compare.py --require-all \
  renders/3_Kajiya reference_renders/3_Kajiya | tee comparison_final.txt
```

**BSDF validation:** all 256 test rows passed (96 opaque, 90 smooth dielectric and 70 frosted glass).

**GGX warp validation:** the development test at alpha = 0.25 passed with one million samples (chi-square 3282.7, 3160 degrees of freedom, p-value 0.0627, PDF error 8.5e-7).

**Final HW4 reference comparison:** 20 passed, 0 failed, 0 with no reference, 0 required files missing. The thresholds are 0.002 for test and compare scenes and 0.010 for hero scenes. See `comparison_final.txt` for the complete results.

## Hero scenes

The Kajiya hero tier contains eight scenes. All eight required images passed the final reference comparison.

| Hero scene | RMSE | Result |
|---|---:|---|
| BarbershopSunOnly | 0.00197 | PASS |
| BarcelonaPavilionSunOnly | 0.00237 | PASS |
| Classroom | 0.00381 | PASS |
| Colonnato | 0.00266 | PASS |
| HallBench | 0.00174 | PASS |
| JunkShop | 0.00138 | PASS |
| LoneMonk | 0.00649 | PASS |
| SanMiguel | 0.00314 | PASS |

## Write-up experiments

The separate HW4 write-up documents BSDF validation, the Furnace test, MIS, environment sampling, Cook/Kajiya comparisons, path-tracing limitations and implementation challenges.

To reproduce the high-sample MIS comparison image:

```bash
./build/gauchoRT VeachMIS --spp 4096 --out renders/try/veach_clean
```

Compare the three VeachMIS variants against this image. The recorded RMSE values are 0.01347 (MIS), 0.08197 (light sampling) and 0.10341 (BSDF sampling). These are noise comparisons against a high-sample render, not the required reference-image acceptance tests.

The Cook/Kajiya comparison uses CornellBox, CornellBoxSpheres and EnvLit.

## Project layout

```text
KajiyaPathTracer/
├── CMakeLists.txt
├── README.md
├── WRITEUP_HW4.md           
├── bsdf-test.txt
├── comparison_final.txt
├── include/                 # Course-facing interfaces
├── src/                     # Integrators, BSDFs, samplers, camera, BVH, lights
├── scenes/                  # HW2, HW3 and HW4 scenes
├── tools/                   # Validation and comparison scripts
├── renders/
│   ├── 1_Whitted/
│   ├── 2_Cook/
│   ├── 3_Kajiya/
│   └── try/                 # Diagnostic and write-up renders
├── models/                  # Course assets
└── textures/                # Course assets
```

## Extra credit

None claimed for HW4.

## AI-use statement

ChatGPT was used to explain course concepts, discuss implementation approaches, assist with debugging and interpretation of numerical tests, suggest diagnostic commands and specific code changes, and help organize and draft documentation. ChatGPT Work was also used to investigate the JunkShop reference mismatch and recommend the emitter-order correction, which was applied manually and validated by rendering the scene again.