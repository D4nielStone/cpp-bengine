# Bubble Engine - Agent Instructions

## Mission

Bubble Engine is a modular C++20 game engine with a native editor. The primary
objective is to stabilize and optimize existing functionality while preserving
compatibility and preparing the architecture for scale.

Prioritize work in this order:

1. Build and dependency failures.
2. Crashes, memory corruption, data races and invalid resource lifetimes.
3. Project and scene persistence, data loss and backward compatibility.
4. Editor/runtime lifecycle and shutdown failures.
5. Rendering, viewport and GPU resource correctness.
6. ECS, physics and scripting correctness.
7. UI consistency and usability.
8. Performance optimization and modular scalability.
9. New features.

Do not introduce unrelated features while stabilizing an existing subsystem.
Prefer measurable improvements to existing resources over speculative rewrites.

## Main stack

- C++20 and CMake
- OpenGL and GLFW
- BGUI for the editor interface
- ECS for entities and components
- Bullet Physics
- Lua scripting
- Assimp for 3D assets

## Repository map

- `commons/`: reusable rendering, ECS, resource and runtime functionality.
- `apps/editor/`: native editor, panels, tools and editor systems.
- `apps/project/`: project and scene persistence shared by editor and runtime.
- `apps/`: editor, standalone runtime and optional local MCP server.
- `apps/editor/core/` and `apps/editor/services/`: editor state, commands and services.
- `apps/mcp/`: local MCP protocol handling; keep it separate from UI and engine state.
- `docs/`: feature guides, API contracts and stabilization evidence.
- `external/cpp-bgui/`: maintained BGUI submodule; follow its own `AGENTS.md`.
- `tests/`: automated tests.

The project creation system provides Empty and FPP templates; no sample game
assets are bundled. Inspect the actual repository before assuming an API,
class, function or file exists.

## Optimization and stabilization principles

- Optimize existing bottlenecks with evidence before adding caches, parallelism,
  pools or other complexity.
- Keep hot paths allocation-free, branch-light and independent of unnecessary
  serialization or repeated disk/GPU work.
- Measure the affected scale: frame time, allocation count, memory usage,
  startup time, asset lifetime or data size as appropriate.
- Preserve correctness and API behavior unless an intentional migration has
  been requested and documented.
- Avoid premature abstractions. Add an abstraction only when it removes
  duplicated behavior or creates a clear, stable ownership boundary.
- Keep changes small and reversible. Prefer targeted fixes over broad rewrites.
- Remove dead, duplicate or redundant systems only after verifying no behavior
  or public API depends on them.
- Never trade data integrity or resource lifetime safety for performance.

## Modularization and scalability

- Preserve existing module boundaries and namespaces.
- Keep reusable engine functionality in `commons/`; keep editor-specific logic
  in `apps/editor/`.
- Keep project persistence in `apps/project/` and keep `apps/mcp/` protocol
  handling independent of UI and engine state.
- One responsibility per target, subsystem and public utility. Do not introduce
  duplicate managers or systems.
- Search for existing implementations before adding abstractions or dependencies.
- Prefer explicit interfaces and dependency injection over global mutable state.
- Ensure new components have clear ownership, lifetime and teardown behavior.
- Structure code for independent build and test targets where practical.
- Avoid adding dependencies between modules unless ownership and cycle direction
  are clear.
- Preserve CMake target modularity and supported toolchains. Do not hardcode
  developer-specific absolute paths.
- Reuse existing namespaces and naming conventions.
- Preserve public APIs. If an API change is necessary, document compatibility
  and migration explicitly.

## Git and workspace safety

- Inspect `git status` in the engine and every affected submodule before editing.
- Preserve existing uncommitted work and do not reset or discard unrelated changes.
- Do not stage or commit unrelated files.
- Never modify a third-party dependency unless explicitly authorized. BGUI work
  belongs in `external/cpp-bgui/` and must follow that submodule's instructions.

## C++ requirements

- Use C++20 and existing ownership/lifetime conventions.
- Prefer RAII and smart ownership; avoid raw owning pointers.
- Prevent dangling references, use-after-free, iterator invalidation and
  context/resource access after destruction.
- Validate dimensions, handles and external paths before use.
- Avoid per-frame allocations and unnecessary copies.
- Do not introduce global mutable state without strong justification.
- Keep headers focused and avoid unnecessary includes.
- Keep comments limited to non-obvious invariants and tradeoffs.
- Use the namespaces declared by the relevant module, including `commons`,
  `bgui`, `editor::ui` and `Bubble` where applicable.

## ECS requirements

- Respect entity and component lifecycles and active-system iterators.
- Never retain component references without verified lifetime guarantees.
- Handle entity deletion and component removal safely.
- Do not duplicate component state without a synchronization strategy.
- Property animations use `commons::animation` components referencing reusable
  `.banim` animation_clip assets, with playback in `animation_system`.
- Keep curves out of scene component records. Use stable property names and
  optional component animation-property methods; validate setters.
- Resolve live targets on each animation sample. Never reload serialized
  components/assets every frame.
- Preserve tracks through save/load and entity copy/paste, and verify component
  identity for undo/redo.
- Preserve dirty animation assets after entity deletion or reassignment and
  detect conflicting disk edits before overwriting.
- Keep automatic recording behavior: do not add prospective channel pickers,
  manual capture workflows, previews or undo/redo into recording.
- Preserve serialization compatibility whenever possible.

## Rendering and resource requirements

- Respect OpenGL context ownership and GPU resource lifetimes.
- Never access GPU resources after their context is destroyed.
- Validate framebuffer and texture dimensions and handle viewport resizing safely.
- Restore relevant OpenGL state after rendering operations.
- Avoid unnecessary framebuffer recreation and synchronous GPU work.
- Batch or reuse resources only when lifetime and correctness remain clear.
- Verify rendering changes do not break editor overlays or gizmos.

## BGUI and editor requirements

- Reuse existing BGUI widgets and layout systems.
- For new custom dock panels, prefer `bgui::panel_facade`
  (`panel_facade.hpp`) and `bgui::panel_content`.
- Use native widgets and `add<T>()` for specialized controls instead of
  introducing a second UI system.
- The facade borrows widgets; the BGUI tree owns them. Do not retain borrowed
  views or widget references after removing a window or replacing the root layout.
- Keep panel lifecycle in `editor_panel`/`panel_manager`; keep ECS, project state
  and undo separate from the BGUI facade.
- Preserve docking, floating windows and panel modularity.
- Avoid hardcoded screen coordinates when layout data is available.
- Prevent intermediate inconsistent layout states.
- Keep input handling consistent across viewport, gizmos and panels.
- Respect widget ownership and destruction rules.
- Do not add dependencies on unimplemented BGUI APIs.
- See `docs/EDITOR_PANELS.md` and
  `external/cpp-bgui/docs/PANEL_FACADE.md` for extension patterns.

## Project persistence

- Preserve project and scene data integrity.
- Validate file paths and serialized data.
- Prefer atomic or recoverable save operations.
- Handle malformed and missing files gracefully.
- Maintain compatibility with existing project formats when possible.
- Add regression tests for serialization changes.
- Never silently discard user data.
- Startup must resume the last successfully opened available project.
- Keep the menubar Project Manager connected to the main manager and preserve
  unsaved-change guards and workspace saving.
- Never nest the native window loop to show the Project Manager.

## Lua API

- Use the current project-loading architecture.
- Inspect existing Lua bindings before adding or changing APIs.
- Every API change - addition, removal, signature, type, default, lifetime or
  behavior - must update `docs/LUA_API.md`, relevant Lua API guides/examples,
  in-editor API reference/completion, visual scripting commands and argument
  fields, and affected Empty/FPP templates in the same change.
- Add binding and visual representation regression coverage. Document
  intentional compatibility limits.
- Never expose visual commands for APIs absent from the runtime or setters for
  read-only properties.
- Validate entity and component references exposed to Lua.
- Report script errors without crashing the editor.
- Preserve existing scripts unless an API migration is explicitly requested.

## Build and validation

- Prefer existing package managers, linters, formatters and CMake targets.
- For integrated builds and CTest, use:
  `scripts/build.sh <build-dir> --test`
- Check current CMake options before selecting reduced builds.
- BGUI also supports standalone headless tests.
- For BGUI changes, record evidence and validation limits in
  `docs/STABILIZATION.md`.
- Run the smallest relevant test/build that covers the change, then expand only
  if results or affected dependencies require it.

For every behavioral or performance change:

1. Identify affected modules and resource lifetimes.
2. Reproduce or benchmark the original issue when possible.
3. Define the smallest correct implementation and expected measurable result.
4. Add or update focused regression tests or benchmarks.
5. Build affected targets.
6. Run relevant CTest or module tests.
7. Check warnings, lifetime hazards and resource cleanup.
8. Review the complete diff and check for unintended behavior changes.

Never claim a build or test passed unless it was executed successfully.
If validation cannot run, state the exact limitation.

## Completion criteria

A task is complete only when:

- The requested behavior is implemented.
- Public interfaces remain compatible or a migration is documented.
- Resource ownership and teardown remain valid.
- Relevant tests/builds have passed or the limitation is disclosed.
- The diff contains no unrelated changes or speculative features.
- The result improves maintainability or scalability without sacrificing
  backward compatibility.
