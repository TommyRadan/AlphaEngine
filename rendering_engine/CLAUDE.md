# Renderer

`alpha_render` turns [render-world proxies](render_world.hpp) into frames.
[Runtime extraction](../runtime/render_extraction.cpp) owns the connection to scene nodes.
Use the [GPU interface](gpu/CLAUDE.md) for device work and the [asset cache](resources/asset_cache.hpp) for shared resources.
Keep runtime, platform and backend-specific headers out of renderer code.

## Following a frame

Start with `renderer::init`, `renderer::render` and `renderer::begin_view` in [renderer.cpp](renderer.cpp).
Separate choices about what a device can run from creating the resources for it.
[`plan_render_features`](render_feature_plan.hpp) resolves capabilities and fallbacks from plain data.
Exercise decisions in the [feature plan tests](../tests/rendering_engine/render_feature_plan_tests.cpp), including a limited device.

A frame may contain several views.
Keep per-view targets, histories and resources associated with the correct view.
Check [view state tests](../tests/rendering_engine/pass_view_state_tests.cpp) when adding persistent state.

## Adding a pass

1. Implement [`pass`](passes/pass.hpp) with a unique name and a `record` method.
   Give pipelines the attachment formats of their target.
2. In `declare_io`, describe reads, writes and initial resource states using [typed keys](passes/frame_resources.hpp).
   Declare side effects when work must survive even if no later pass reads its output.
3. In `prepare`, look up inputs and publish outputs through the view's [resource store](passes/resource_store.hpp).
   Passes exchange resources without holding pointers to each other.
4. Register through `renderer::add_pass` with a named stage or a position relative to another pass.
   Register built-ins in `renderer::init`.
   Game modules and tools can add their own passes between frames.

If an enabled pass disappears, inspect [frame graph culling](passes/frame_graph.hpp) and the declared route from its outputs to the final target.
Test ordering and resource lifetime in [frame graph tests](../tests/rendering_engine/frame_graph_tests.cpp).

## Materials and verification

[The material library](material_library.hpp) owns templates shared by instances.
Keep shader paths, vertex format, parameters, textures and keywords consistent with the [shader declarations](../shaders/CLAUDE.md).
For a material graph, trace the [native example](../tests/consumer/native_game/content/shaders/consumer/standard.matgraph.json) through `register_graph`.

Use the [material tests](../tests/rendering_engine/material_library_tests.cpp) for binding and pipeline behaviour on the null device.
For visible output, follow the [capture comparison procedure](../AGENTS.md#verification).
