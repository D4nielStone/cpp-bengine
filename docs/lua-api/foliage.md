# Foliage fields

`Renderer:ConfigureFoliage(json)` replaces the renderer's ordinary geometry submission with a deterministic GPU-instanced rectangular field. The renderer must already have a model. `Renderer:ClearFoliage()` restores ordinary rendering; it does not erase existing mesh instances. Both methods reject removed components, like other Renderer instance methods.

JSON is limited to 65536 bytes. Settings replace the previous configuration; omitted keys take defaults. Invalid settings raise a Lua error without changing the previous field. Species are distinct **zero-based mesh indices** in the existing model (unlike the one-based ordinary Lua mesh API). Materials are reused, including their albedo textures. Optional `lod1` and `lod2` arrays have the same length as `species` and also contain zero-based mesh indices. Custom material vertex and fragment shaders are replaced by the built-in foliage/PBR pipeline. Alpha below 0.4 is cut out in both color and shadow passes.

The field is centered on its entity's local XZ plane, at local Y=0, and follows its world transform. An optional square grid, `heights`, supplies local Y samples in row-major Z/X order from minimum X/Z. Supply 2–49 samples per axis (at most 10,000 units in absolute height). The field interpolates the two terrain triangles per cell across the top-right/bottom-left diagonal. Omit the grid for level ground. Each plant has no ECS entity, collider, Lua object or CPU animation update. Existing model meshes must be root-centered, with stems pointing toward positive Y. Use a model containing separate complete plant meshes for distinct species, rather than split stem/petal submeshes.

```lua
-- Attach to an entity that already has Renderer and Transform components.
function onCreate()
    local renderer = gameObject:GetComponent("Renderer")
    assert(renderer ~= nil)
    renderer:ConfigureFoliage([=[{
      "width": 24, "depth": 36, "chunk_size": 6,
      "density": 20, "seed": 138,
      "species": [0],
      "min_scale": 0.7, "max_scale": 1.3,
      "near_distance": 8, "middle_distance": 20,
      "far_distance": 45, "transition": 3,
      "shadow_distance": 20, "wind": 0.25,
      "player": 0, "radius": 0.75, "recovery": 1.5
    }]=])
end
```

Set `player` to the numeric ID of a live entity with Transform, or 0 to disable new interaction stamps. Deleted/missing targets stop stamping; existing marks recover. Player positions are resolved on every preparation, not retained as component references. `radius` and recovery are in field-local units and seconds respectively. Recovery is exponential (time constant), not a fixed deadline. Interaction uses two 256×256 RGBA16F textures for the entire field; large fields have lower spatial interaction resolution. The swept segment covers fast motion, including teleports. There is no synchronous interaction readback.

Distribution defaults: width/depth 32, chunk size 8, density 16, seed 1, species [0], scale 0.7–1.3. LOD defaults: distances 8/20/45, transition 3, shadows 20. Wind 0.25, player 0, radius 0.75, recovery 1.5. Distances use world units. Transitions must be positive and no wider than either gap between consecutive LOD distances. Near < middle < far; shadows cannot exceed far.

LOD continuously reduces density to 45%, then 15%, then zero. Stable prefix ranks and smooth vertex scaling avoid discrete LOD state oscillation. Optional `lod1` and `lod2` arrays map each species to a model mesh for simplified geometry. Empty arrays reuse the preceding geometry. Adjacent meshes scale through a continuous transition; no discrete state oscillation or CPU instance rebuild occurs. Billboards are not generated automatically. Density selection is conservative per chunk; offscreen chunks are culled separately for camera and shadow frusta. Wind and interaction use the same vertex shader in both passes. Shadows stop conservatively by chunk distance. Compact instance records stay resident until configuration changes. OpenGL 3.3 uses texture buffers and instanced draws; no compute, persistent mapping, indirect-draw extension or CPU per-plant frame update is required.

Budgets: at most 1,000,000 plants, 16,384 chunk/species groups, 32 distinct species, density 0–256, field dimensions up to 10,000, chunks 1–256, scale up to 32. Invalid/unbounded data is rejected before generation. A GPU with a smaller GL_MAX_TEXTURE_BUFFER_SIZE logs an explicit capacity error and skips that field; reduce density or split it into multiple fields. The inspector exposes a Foliage Field toggle, integer seed/player IDs, mesh-index arrays, and numeric distribution, LOD, wind and recovery controls. Mesh lists use bracketed arrays such as [0,1,2]. Scene save/load and copy/paste preserve the recipe, not generated plant transforms or transient interaction textures.

For chunks that intersect a frustum plane, the vertex shader also checks each plant's conservative wind/interaction bounds and clips the entire plant before deformation. This edge check runs on the GPU in both camera and shadow passes. Whole offscreen chunks are omitted from draw submission.

In the editor's Scene view, move the free camera to inspect the main game camera's foliage and instanced meshes from the side. Turning the game camera changes which instances are drawn, and its position controls foliage LOD. With no game camera, the Scene camera controls both. Shadow passes use the light's frustum so offscreen plants can still cast shadows.
