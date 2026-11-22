# Foliage implementation and validation

The specialized field lives in `Bubble::foliage`, attached to the existing `commons::renderer`. Ordinary mesh instances and their Lua API remain compatible. A field submits its existing model meshes through resident texture buffers, with one compact 32-byte record per plant. No plant entities, colliders or per-frame CPU transform updates are created.

Distribution is rectangular in the entity's local XZ plane. Generation, allocation and upload happen on configuration changes. Chunks/species groups are bounded, tested against camera or light frusta, and submitted with OpenGL instanced draws. Stable prefix ranks reduce distant density; the vertex shader smoothly transitions both density and optional authored LOD meshes. This avoids discrete LOD state oscillation. Species, scale, rotation and brightness are seeded deterministically.

Two 256×256 RGBA16F textures hold field-local interaction. A fullscreen GPU pass decays the previous map and stamps the swept segment between resolved player positions. Color and shadow passes use the same deformation shader and interaction map. Alpha cutout and UV transformations match; shadow distance is limited separately. The runtime performs no interaction-map readback. GPU state and context-sensitive resource deletion are covered by tests.

The native inspector exposes activation, seed, player entity ID, species/LOD mesh arrays, dimensions, chunk size, density, scale, distances, wind, interaction radius and recovery. Renderer persistence retains the recipe; generated transforms and transient marks are not serialized. Lua uses `Renderer:ConfigureFoliage(json)` and `Renderer:ClearFoliage()`, with live-component validation and atomic rejection of invalid settings. The API reference reads the Markdown guide; completion, visual commands, argument slots, examples and both script presets include the new methods. See [the full contract](lua-api/foliage.md).

## Reproduction

```sh
BENGINE_BUILD_JOBS=1 scripts/build.sh /tmp/bengine-profiler-build --test
cmake -S . -B /tmp/bengine-profiler-build -DBENGINE_BUILD_BENCHMARKS=ON
cmake --build /tmp/bengine-profiler-build --target bengine_foliage_benchmark --parallel 1
MESA_GL_VERSION_OVERRIDE=3.3 /tmp/bengine-profiler-build/tools/benchmarks/bengine_foliage_benchmark /tmp/foliage-results
```

The benchmark requests an invisible 1280×720 OpenGL 3.3 context, runs 60 warmup and 300 measured submissions per path, and compares the existing uniform batches/vegetation shader with the resident field path. The same 32,768 generated root positions, scales and rotations feed both. Foliage additionally uses chunk culling, density LOD and its GPU interaction pass; the existing vegetation shader has a different wind-noise implementation. This is a complete-path comparison, not an isolated buffer-upload experiment.

CPU measurements are command submission time, including driver backpressure, without presentation or frame pacing. GPU measurements use elapsed-time queries. Results are collected after submission; the final `glFinish` belongs only to the benchmark. Actual loop durations, draw/instance counters and GPU times are exported through the existing profiler. The profiler retains its bounded history; exported captures contain the retained tail, while aggregate measurements cover all 300 samples. Logical allocation sizes exclude driver overhead and are not measured VRAM residency.

## Validation results

Pending final integrated run and repeated benchmark.

## Scene application

The supplied images were recovered from the referenced chat. The root scene at `/home/d4nl/New Project/project.scene` matches the screenshot's greenhouse scale and positions. The manifest initially pointed at a historical scene under `captures`; that historical scene was not used as the final art source.

A cloned scene, `foliage-greenhouse.scene`, was composed and selected through the local native MCP server. The original root scene remains unchanged. A saved original manifest and scene are in the project's `captures/foliage-validation-kh93jbpt` directory. Existing absolute references to the engine's primitive model prevented writing the entire clone through `write_asset`; an exact filesystem clone followed by MCP `compose_scene` preserved these existing references while applying only the light, camera post-processing and two new field records.

The variant adds 4,800 plants in two fields, with 6-unit chunks and three flower species. Nine authored low-poly meshes provide three geometry levels. The existing greenhouse, beds, player, scripts, camera hierarchy and colliders are preserved. The light direction/rotation, color and atmospheric density were adjusted for a golden backlight and stronger contrast. Fixed-camera benchmark copies disable scripts and detach their camera solely for reproducible inspection; the selected scene retains gameplay behavior.

## Limits

- Rectangular fields can follow the terrain triangle grid via the optional heights array. The terrain generator bakes this grid into grass.lua. No per-plant raycasts are needed.
- Interaction resolution covers the entire field. Large fields have lower spatial precision; split them as needed. Recovery is exponential. Teleports stamp the entire swept segment.
- Geometry LOD requires authored model meshes. Transitions scale the two geometries; automatic billboards and screen-space dithering are not implemented.
- The renderer's custom material shaders are replaced by the built-in Foliage/PBR path while a field is active. Albedo textures and material properties remain usable. Species must reference complete plants, not independently scattered stem/petal submeshes.
- A field exceeding the GPU's `GL_MAX_TEXTURE_BUFFER_SIZE` logs a capacity error and is skipped until reconfigured. The per-field generation cap is one million plants; this is not a promised performance target.
- Validation uses the available Intel ADL GT2 integrated GPU. It does not establish performance on every Intel UHD model, driver or resolution.
- Existing scenes remain loadable. New recipes require this foliage-enabled build; older 0.1.5 builds do not implement the field recipe. Original scenes are retained for use with older builds.
- No ASan/UBSan run or driver-level resident-memory measurement is claimed. No release was published.
