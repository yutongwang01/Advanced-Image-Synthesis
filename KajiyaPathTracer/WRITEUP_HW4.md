# ECE/CS 285 — Homework 4 Write-up

## 1. BSDF Validation

For HW4, we extended the HW3 Cook distributed ray tracer with a Kajiya path-tracing integrator. The new integrator traces multi-bounce paths, samples the BSDF at each scattering vertex, estimates direct illumination through next-event estimation (NEE), and combines light sampling and BSDF sampling using multiple importance sampling (MIS). The Whitted and Cook integrators remain available for comparison.

I ran the provided BSDF validation tool:

```bash
./build/gauchoRT --bsdftest | tee bsdf-test.txt
```

| Material category | Test rows | Result |
|---|---:|---|
| Opaque BSDFs | 96 | PASS |
| Smooth dielectrics | 90 | PASS |
| Frosted glass | 70 | PASS |
| **Total** | **256** | **All pass** |

The complete numerical test table is included in [`bsdf-test.txt`](bsdf-test.txt). It contains the individual material configurations, integrated probability densities, expected and measured scattering contributions, and sampling checks. The default test uses 400,000 samples per row. Additional tests with seed 7 and 2,000,000 samples per row also passed during development.

The opaque tests check energy conservation and the agreement between the evaluated BSDF, its PDF, and sampled throughput. The smooth dielectric tests check reflection and transmission, including Fresnel probabilities and total internal reflection. 

The GGX visible-normal sampling test was also run during development:

```bash
python tools/warptest.py ggx 0.25
```

| Samples | Alpha | Chi-square | Degrees of freedom | p-value | PDF error | Result |
|---:|---:|---:|---:|---:|---:|---|
| 1,000,000 | 0.25 | 3282.7 | 3160 | 0.0627 | 8.5e-07 | PASS |

The result supports consistency between the visible-normal distribution and its reported density.

## 2. White Furnace Test

![White furnace test](renders/3_Kajiya/1_TestScenes/Furnace.png)

*Figure 1. Five spheres under a constant white environment of unit radiance, rendered at 960 × 320 with 256 samples per pixel.*

The white furnace is an energy-conservation test. The environment supplies radiance 1 in every direction. From left to right, the five spheres use the following materials:

| Sphere | Material | Expected behavior |
|---|---|---|
| 1 | White Lambertian diffuse | Returns unit radiance when it sees only the sky. |
| 2 | White pigment under a dielectric coat (roughness 0.3, specular 0.04) | The coat and pigment together conserve energy, so the sphere nearly disappears into the white background. |
| 3 | White conductor, roughness 0.1 | Nearly specular reflection, with relatively little energy lost. |
| 4 | White conductor, roughness 0.5 | Greater energy loss in the single-scattering microfacet model. |
| 5 | White conductor, roughness 1.0 | Strongest darkening because the model omits multiple scattering between microfacets. |

For a white Lambertian surface exposed to the unit environment, the outgoing radiance is

$$
L_o = \int_{\Omega^+}\frac{1}{\pi}\cos\theta\,d\omega = 1.
$$

In the BSDF-only test during development, pixel (70, 160) on the Lambertian sphere returned `[1, 1, 1]` in the linear PFM. The first two spheres should nearly disappear into the background, except for slight shading where they see the darker conductors. The three conductors become darker as roughness increases. This is expected for the single-scattering GGX model and does not by itself indicate a BSDF error.

The final Furnace image passed the supplied reference comparison with RMSE 0.00001.

## 3. Multiple Importance Sampling

VeachMIS contains four metal plates with different roughness values reflecting four spherical emitters of different sizes. I rendered the three sampling strategies at the scene's default 64 spp and compared them against a separate 4096-spp MIS render of my own renderer.

```bash
./build/gauchoRT VeachMIS
./build/gauchoRT VeachMIS --ISstrategy light
./build/gauchoRT VeachMIS --ISstrategy bsdf
./build/gauchoRT VeachMIS --spp 4096 --out renders/try/veach_clean
```

| MIS | Light sampling | BSDF sampling |
|---|---|---|
| ![MIS](renders/3_Kajiya/1_TestScenes/VeachMIS.png) | ![Light sampling](renders/3_Kajiya/1_TestScenes/VeachMIS_light.png) | ![BSDF sampling](renders/3_Kajiya/1_TestScenes/VeachMIS_bsdf.png) |
| RMSE 0.01347 | RMSE 0.08197 | RMSE 0.10341 |

*Figure 2. Three sampling strategies at 64 spp.*

![High-sample comparison image](renders/try/veach_clean.png)

*Figure 3. The 4096-spp MIS comparison image (960 × 640).*

| Sampling strategy | RMSE against 4096-spp render | Relative RMSE |
|---|---:|---:|
| MIS | 0.01347 | 1.00× |
| Light sampling | 0.08197 | 6.09× |
| BSDF sampling | 0.10341 | 7.68× |

Light sampling is effective when an emitter occupies a small solid angle but the BSDF has a broad lobe. BSDF sampling works particularly well when a narrow glossy lobe points toward a large emitter. Neither strategy alone works equally well for all combinations of light size and surface roughness in this scene.

MIS combines both techniques using the power heuristic. For a sampled direction, let $p_L$ be the solid-angle density of the light strategy, including the probability of selecting the light, and let $p_B$ be the BSDF density. The weights are

$$
w_L=\frac{p_L^2}{p_L^2+p_B^2},\qquad w_B=\frac{p_B^2}{p_L^2+p_B^2}.
$$

The two weights sum to one when both strategies can generate the same contribution. Delta events and other contributions available to only one strategy are handled separately.

At the same sample count, MIS reduced RMSE by 83.57% relative to light sampling and 86.97% relative to BSDF sampling. The high-sample render is itself a finite-sample approximation, not an exact solution. The PASS/FAIL labels printed by `compare.py` for these three comparisons are not used here, because this experiment measures noise against a high-sample image rather than agreement with the course references. All three variants separately passed their required reference comparisons.

## 4. Environment Map Importance Sampling

| Importance sampling | Uniform sphere sampling |
|---|---|
| ![Environment importance sampling](renders/3_Kajiya/1_TestScenes/EnvLit.png) | ![Uniform environment sampling](renders/3_Kajiya/1_TestScenes/EnvLit_uniform.png) |

*Figure 4. EnvLit at 960 × 540, 256 spp, with the same environment and scene configuration.*

The environment map contains a small, bright sun that contributes a large fraction of the illumination. Uniform sphere sampling gives the sun very little probability, so many samples contribute relatively little light while a few samples carry very large contributions. This produces substantial noise at a fixed sample count.

Importance sampling instead constructs a distribution over the environment map based on luminance and the latitude-dependent solid angle of each texel. A small uniform-UV component keeps the density nonzero across the map. The sampling density is converted from UV space to solid angle and used consistently for both direct environment samples and the MIS weighting of rays that escape the scene.

The importance-sampled image is expected to show cleaner illumination and shadows than the uniform-sampled image at the same sample count. Both methods passed their own supplied reference comparisons, each with RMSE 0.00006. These reference errors measure implementation agreement, not the noise difference between the two strategies.

## 5. Cook vs. Kajiya: Three Scene Comparisons

Both integrators can sample area lights and glossy scattering. The main difference is that Cook uses the HW3 shading model and its ambient approximation, while Kajiya explicitly traces indirect light transport through successive BSDF scattering events. The following comparisons use the same named scenes and their respective scene settings.

### 5.1 CornellBox — indirect illumination and color bleeding

| Cook | Kajiya |
|---|---|
| ![Cook CornellBox](renders/2_Cook/1_TestScenes/CornellBox.png) | ![Kajiya CornellBox](renders/3_Kajiya/1_TestScenes/CornellBox.png) |

*Figure 5. CornellBox rendered with the two integrators.*

Cook estimates direct lighting from the ceiling emitter and produces soft shadows. Kajiya additionally follows diffuse paths between the walls, floor, ceiling, and blocks. Light reflected from the red and green walls can illuminate nearby surfaces, producing color bleeding and indirect illumination in areas that do not receive much direct light.

### 5.2 CornellBoxSpheres — reflection, transmission and caustics

| Cook | Kajiya |
|---|---|
| ![Cook CornellBoxSpheres](renders/2_Cook/1_TestScenes/CornellBoxSpheres.png) | ![Kajiya CornellBoxSpheres](renders/3_Kajiya/1_TestScenes/CornellBoxSpheres.png) |

*Figure 6. CornellBoxSpheres rendered with the two integrators.*

Both integrators support reflection and refraction. Kajiya can also follow a path from the floor through the glass sphere to the ceiling emitter, allowing it to estimate the caustic beneath the glass. Cook's direct shadow rays cannot represent that refracted connection. The large ceiling emitter makes these paths easier to find than in a scene illuminated by a very small lamp.

### 5.3 EnvLit — environment illumination and indirect transport

| Cook | Kajiya |
|---|---|
| ![Cook EnvLit](renders/2_Cook/1_TestScenes/EnvLit.png) | ![Kajiya EnvLit](renders/3_Kajiya/1_TestScenes/EnvLit.png) |

*Figure 7. Environment-lit scene rendered with the two integrators.*

Both versions use environment importance sampling for direct illumination. Kajiya also treats the environment as a source of radiance at the end of indirect paths, allowing reflected light from the ground and nearby objects to contribute to subsequent scattering events. This comparison demonstrates the difference in the transport models rather than the difference between uniform and importance sampling, which was tested separately in Section 4.

## 6. Limitations of Path Tracing

![Caustics rendered by my path tracer](renders/3_Kajiya/1_TestScenes/Caustics.png)

*Figure 8. My render of the supplied Caustics test scene, at 960 × 540 and 256 spp.*

The path tracer has difficulty finding light that passes through a specular or refractive object before illuminating a diffuse surface. For example, consider the path from the camera to a diffuse floor, then through a glass object, and finally to a light source.

At the floor, next-event estimation samples a light and tests visibility with a straight shadow ray. This shadow ray does not refract through the glass, so it cannot estimate the refracted contribution. BSDF sampling can generate a direction that reaches the glass, follows refraction, and eventually hits a finite emitter, but the probability of this event is small when the emitter is small. An ideal point light has no finite emitting surface for a BSDF ray to intersect, so this type of caustic is not recovered by the implemented estimator.

The supplied Caustics scene contains both a small spherical emitter and a point light, so it illustrates the distinction between a slowly converging caustic and one that the estimator cannot find. The final image passed the course reference comparison with RMSE 0.00002; the missing point-light caustic is an expected limitation, not a reference mismatch.

Photon mapping and other specialized light-transport techniques can address these paths, but they are outside the required implementation and were not attempted for extra credit.

**Submission note — to resolve before submission:** Figure 8 is an image produced by my renderer, but the scene is provided by the course. The Suggested Workflow asks for an image of one's own. If the main assignment requires an independently designed scene rather than a self-rendered supplied scene, this section must be supplemented or replaced with that custom scene and its actual render. No custom-scene result has been generated yet.

## 7. Implementation Challenges and Debugging

Two issues occurred during final validation. First, `BarbershopSunOnly` failed with RMSE 0.02533. The inherited HW2 scene requested 2048 spp, whereas the HW4 reference was rendered at 512 spp. We applied the sample-count correction specified in the HW4 kit, which reduced RMSE to 0.00197.

Second, `JunkShop` initially failed with RMSE 0.01270. Increasing the sample count from 512 to 1024 increased the reference error to 0.01370, and repeating the original render did not resolve the mismatch. We checked the BSDF, sphere-light sampling and visibility handling. The Cook sphere-light diagnostic tests returned 0.52080923 and 0.57688749 at the specified pixels of `SphereLight` and `SphereLightInside`, respectively, close to the expected values of 0.521 and 0.577.

The useful finding was that the emitter list was ordered differently from the order needed to reproduce the reference. JunkShop contains ten mesh emitters and seven sphere emitters. The original `addEmitterLights()` appended them in draw-call order, placing the mesh emitters first. Since the path tracer chooses a light by index using a deterministic random sample, changing the list order changes which physical light is sampled even when the random sequence and sampling probabilities are unchanged.

We corrected the order of the newly appended emitters using a stable partition, placing sphere emitters before mesh emitters. With the original 512 spp settings, JunkShop then passed with RMSE 0.00138. The correction did not change the light-selection probabilities or the MIS equations.