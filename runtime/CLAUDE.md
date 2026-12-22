# Runtime

`alpha_world` owns engine lifetime, simulation and the scene model.
Start with [`engine.cpp`](engine.cpp) for subsystem wiring and [`engine_services`](engine_services.hpp) for the non-owning view supplied to scenes.
A standalone scene may have no services.
Optional features may also leave individual pointers null.

## Frame lifecycle

[`engine::tick`](engine.cpp) advances the clock and services pending I/O before running the [scheduler](scheduler.cpp).

1. `input` runs once per frame.
2. Each fixed step runs `scripts_fixed`, `physics` and `post_physics` in order.
   A frame can run zero or several steps.
3. `update`, `animation`, `transform_propagation` and `audio` run once.
4. Only a frame that draws runs `render_extract` and the renderer.
   Headless and minimised frames still run the simulation schedule.

Register systems in the stage that owns their work.
Use [`engine_order`](scheduler.hpp) for ordering relative to existing systems.
Keep the returned `system_registration` alive for the lifetime of the system.
Choose `while_paused` and scaled or unscaled time deliberately.
Check [scheduler tests](../tests/runtime/scheduler_tests.cpp) when changing order or pause behaviour.

## Nodes and components

- Hold a [`node_handle`](node_handle.hpp) for a non-owning reference that survives a frame.
  Resolve it at use time because a destroyed node's slot can be reused.
- During traversal, use [scene deferred commands](scene.hpp) for destruction, removal and hierarchy changes.
  Creation and attachment have their own rules in the scene API.
- Put component hooks and update order next to the [component](component.hpp).
  Register persistent engine types and fields in the relevant `components/component_types_<area>.cpp`.
  [The central registration function](components/component_types.cpp) fixes area order.
  Game modules use `REFLECT_TYPES()`.
- [Reflection](reflection.hpp) drives both persistence and cloning.
  Use a handle field for data copied in memory but excluded from scene files.
  Check [scene round trips](../tests/runtime/scene_serializer_tests.cpp), cloning and prefab overrides when changing fields.
- Saving a [split scene](scene_serializer.hpp) deletes only the object files that are the scene's own (`scene::own_files`).
  One loaded in part lists the objects it holds back.
  Code that writes a scene's file must keep their object files or refuse the scene.

## Crossing subsystem boundaries

During [render extraction](render_extraction.cpp), components update render proxies after transforms settle.
Use [render space helpers](render_space.hpp) to express double-precision world positions relative to the render origin.
Release proxies on destruction and preserve activation order where it affects drawing.

For [world streaming](world_streaming.hpp), distinguish loading a cell from activating it.
Test transitions in both directions, including handoff to a coarser representation, cancellation and restoring a save.
See the [streaming tests](../tests/runtime/world_streaming_tests.cpp).

Lua scripts use the [behaviour lifecycle](scripting/lua_behavior.hpp).
For new bindings, use the relevant `scripting/*_bindings.cpp` and `function_member` in [`lua_state.hpp`](scripting/lua_state.hpp) for usertype functions.
Keep the [Lua annotations](scripting/api.lua) and behavioural contracts in sync with the implementation.
The [Lua API tests](../tests/runtime/lua_api_tests.cpp) compare declared functions with the host's bindings.
