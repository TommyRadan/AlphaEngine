# GPU interface and backends

`alpha_rhi` exposes [devices](device.hpp), [command encoders](command_encoder.hpp) and typed resource handles.
It depends on core.
Keep backend-native objects under [backend/](backend).
The separate `alpha_shaderc` executable also links assets to generate material graph shaders.

## Device contracts

- The runtime supplies [`surface_desc`](surface.hpp) and drawable dimensions.
  Handle resize and suspension without looking up a platform window.
- A [handle](handle.hpp) holds an index and generation.
  `valid()` checks for a nonzero ID.
  A backend lookup still needs to reject stale generations after slot reuse.
  Keep native resources alive until submitted work that uses them completes.
- Report actual device features, format support and limits.
  Leave the choice of rendering path to the [renderer feature plan](../render_feature_plan.hpp).
  Account for Vulkan, Direct3D 12, Metal, WebGPU and null when changing a shared operation.
- Keep the [coordinate convention](coordinate_convention.hpp) consistent for swapchain and off-screen targets.
  NDC is y-up with counter-clockwise front faces and depth in `[0, 1]`.
  A view of the scene has reversed depth, near 1 and far 0, through [view_depth.hpp](../view_depth.hpp).
  Shadow maps and surface cache cards have near 0 and far 1.
  Window and texture coordinates start at the top left.
  Use the cube-face projection and winding helpers together.

## Pipeline changes

Start with [pipeline descriptors](pipeline.hpp) and [bind-group layouts](bind_group.hpp).
Check the [reflected shader bindings](spirv_reflection.hpp), [per-stage limits](pipeline_limits.hpp) and [vertex inputs](vertex_input.hpp) when layouts change.
Include reload paths and review cache keys whenever compilation inputs change.

[Shader lookup](shader_library.hpp) checks game content before tools overrides and embedded sources.
Keep include resolution consistent across compilation, dependency tracking and caching.
See the [shader guide](../../shaders/CLAUDE.md) for generated bindings and precompiled variants.

## Verification

Test layout and capability decisions without a GPU where possible.
The [null device](backend/null/null_device.hpp) can validate bindings, retain buffer data and count dispatches.
It cannot establish image correctness or native synchronisation.
For backend work, run the affected path with validation and compare captures where the backend is available.
Report any backend that remains untested.
