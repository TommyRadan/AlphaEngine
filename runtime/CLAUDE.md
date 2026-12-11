# `runtime`

This file holds the detail of the `runtime` module; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

The engine and world model.
`runtime::engine` (`runtime/engine.hpp`) owns every subsystem as a `std::unique_ptr`, in dependency order;
nothing looks it up (there is no global engine, and one engine per process is a documented choice the constructor enforces);
`engine::init()` brings each subsystem up (events, audio, input, the VFS mounts of the engine's built-in content
— read-only, under the prefix `engine:/`, from `content.engine_root` or the `engine_content` directory `assets::find_engine_content` finds (`assets/engine_content.hpp`)
— and of each plugin's content (`engine::add_plugin_content`, which the application calls for the project's `plugin_content`), read-only under the prefix of the plugin's name
— and, above them, of the content root — a directory, or an archive of cooked content (`core::archive_mount`)
— and the asset database scanned over both, the engine's content listed under `engine:/` and each plugin's under its name
— `engine::asset_database`, which writes missing meta files only in tools builds and which the asset cache loads by GUID through
— the window, the GPU device against the window's surface, the renderer, the tools, the asset cache, physics, scripting, the scenes) and adds the engine's own systems to the scheduler;
the application's loop (`app/CLAUDE.md`) calls `engine::tick()` until `is_quit_requested()` is true, and the destructor tears every subsystem down in reverse.
On the null graphics backend (`graphics.backend` `null`, `--backend null`) the engine runs **headless** (`engine::is_headless`), as a dedicated server does:
the window brings up SDL's events subsystem alone (`platform::window::init_headless`, so SIGINT and SIGTERM still quit), the mixer has no output,
and the renderer, the asset cache and the materials come up on the null GPU device (`rendering_engine/gpu/backend/null/`), so scenes load as they do on a client,
while each frame skips the `render_extract` stage and the renderer and sleeps out the rest of its share of a second at `graphics.headless_frame_rate` (60 by default, 0 unpaced),
and `--frames` counts these frames.
The game goes in after `init`: the application loads its project's startup scene and runs the bootstraps of the game modules its project names,
from the modules the game offered it (`runtime::game_module_registry`, `runtime/game_module.hpp`, which the game's `app::register_modules` fills).
Game code is handed its engine instead of looking it up: `runtime::engine_services` (`runtime/engine_services.hpp`, `engine::services()`) holds non-owning pointers to the engine's subsystems,
named as the engine's members are (`settings`, `time`, `systems`, `events`, `input`, `window`, `gpu`, `assets`, `asset_database`, `renderer`, `physics`, `scenes`, ...);
a bootstrap receives it next to the persistent scene, the scene manager hands it to every scene it creates (`scene::services()`),
a behaviour reaches it from its hooks through its node's scene (`behavior::services()`),
and the engine's own components reach it the same way from the node their hooks are handed (`runtime::services_of(node)`: an audio component's mixer, a body's physics world, a behaviour's clock).
What runs before anything is attached is handed what it needs:
a reflection setter, component factory or behaviour factory that needs the engine during a scene load takes the loading scene's `const engine_services*` as an extra parameter
(`runtime/reflection.hpp`), and a `mesh_component` built from mesh data takes the device.
A scene no engine created (a unit test's) has no services: its behaviours step by zero seconds and its engine components do nothing that needs a subsystem.

**The frame is an explicit schedule**: `runtime::scheduler` (`runtime/scheduler.hpp`, owned as `engine::systems`) runs named stages in a fixed order — `input`;
the fixed stage, once per fixed step, as `scripts_fixed` → `physics` → `post_physics`;
`update`;
`animation`;
`transform_propagation`;
`audio`;
`render_extract` — and a system is a named function of the frame's `runtime::frame_time` (seconds:
the fixed step or the frame's scaled delta, the unscaled delta, the time scale, the interpolation alpha) added to one stage with `scheduler::add(stage, name, fn, {order, while_paused})`,
which returns an RAII `runtime::system_registration`.
Within a stage systems run by order, then in the order they were added;
the engine's own systems use the orders in `runtime::engine_order`, and game code adds its own systems the same way,
so what runs when never depends on the order anything subscribed to an event in (the event bus carries input, window, collision and quit events, not ticks).
The time scale (the `time.scale` setting, `core::time::set_time_scale` / `set_paused`, Lua's `time.scale` / `time.paused`,
AlphaEditor's Profiler panel) scales the delta the fixed-step accumulator is fed, so it thins out or stops the fixed steps;
while it is 0 the scheduler also skips every system not added with `while_paused` (behaviours' updates, animation, physics interpolation),
so the frame loop, the input, the tools and the UI keep running;
`core::time::step` runs one fixed step and one update of a paused game (a tool's Step, AlphaEditor's say).
**Suspension:** while the game's window is hidden (a browser tab in the background) or minimised, or the OS sent the application to the background (`platform::window`'s `suspend_handler`, `platform/app_suspension.hpp`),
the engine suspends the clock (`core::time::set_suspended`: the time scale reads 0 whatever it was set to, so the game pauses as above) and the mix (`core::audio::set_suspended`, which silences the voices that play unscaled too) at once, as SDL raises the event,
since a hidden tab runs no frame; the next frame's events carry `core::app_suspended` and `core::app_resumed` (Lua's `"app_suspended"` and `"app_resumed"`),
and the first tick back is bounded by `time.max_delta`, as any stall is.
Every stage and system run is timed (`scheduler::stage_timings`, `system_timings`), and the Profiler panel shows the figures.

**Tools** plug into the engine through its extension points (`runtime/tool.hpp`):
a `runtime::tool` (an editor such as AlphaEditor, github.com/TommyRadan/AlphaEditor, or any other tool) is handed to the engine through `engine::add_tool` before `init`
— the application adds the tools its executable registered (`app::application::add_tool`)
— so the engine drives tools without depending on any, in the order they were added (`runtime::tool_host`, device-free and unit-tested):
each comes up right after the renderer against a `runtime::tool_context` (the project the application runs, as it resolved it
— `tool_context::project`, a `runtime::project_info` the application hands over with `engine::set_project` before `init`, since the runtime cannot name `app::project`,
with the project's game modules the executable lacks and skipped, `skipped_modules` — which settings layer gave each setting its value
— `tool_context::settings_sources`, the `core::settings_sources` record `core::load_settings` kept, which the application hands over with `engine::set_settings_sources` — the engine's subsystems
— the scenes, the asset database, the renderer and its views — an overlay renderer it can make and attach to the renderer's debug pass, the play mode and the quit guard);
sees every OS event first (`handle_event`, through the window's event filter, which withholds from the game an input class any tool captures);
starts each rendered frame before the render extraction (`begin_frame`, where it may edit nodes) and finishes it right after (`end_frame`, where it may read the proxies just written),
before the renderer records;
may add systems of its own to any stage of the schedule;
and goes down before the renderer, in reverse order.

The **play mode** (`runtime::play_mode`, `runtime::play_state` over the clock: `play`, `pause`, or `edit`, a game held while a tool authors its scenes) is how a tool plays, pauses or holds the game.

`runtime::scene` is the scene graph: `runtime::node` (a pooled, stable-address transform hierarchy) and per-type-pooled components (`runtime::component_handle`, `runtime::component_store`),
kept at stable addresses and found by a dense per-type id (`runtime::component_type_id`), so a node's `get_component` is an array lookup
— any default- and copy/move-constructible struct can be a component with no registration,
and one that defines `on_fixed_update(node&)` or `on_update(node&)` gets it called once per fixed step or once per rendered frame,
type by type in the order the types declare (a `static constexpr int update_order` member, `runtime::update_order_of`, relative to `runtime::component_order::behaviors`;
never the order components were added in), parents before children within a type (over the scene's walk, a list of the effectively active nodes under the root in depth-first order,
kept until a link or an active flag changes: `scene::fixed_update` and `scene::update` dispatch over it, and return at once when no type has the hook;
`scene::each_visited<C>` visits one type in the same order).
A node composes and caches its own world matrix (`node::world_matrix`, `node::world_version`;
`core::transform` holds the local pose only) and recomputes it only when its pose, its parent or its parent's matrix changed;
positions are doubles (`core::transform`'s position, `node::world_matrix` as a `core::math::dmat4`, `world_position` and `set_world_position`), so a node far from the origin keeps its place,
and code written against float positions narrows them implicitly;
scene files, prefabs and save games write a position at the double's precision, Lua's `vec3` holds doubles (every float vector a binding takes or returns crosses through it, `runtime/scripting/lua_state.hpp`),
physics, navigation, the audio stage and perception take them as doubles, and replication as floats;
`scene::propagate_transforms` settles every matrix in one pass over the walk, parents first, and skips it when no pose or link has changed since the previous pass.
Code that keeps a node across frames without owning it — an animator's bound nodes, a pending glTF spawn's parent, a tool's selection, a script's node
— holds a `runtime::node_handle` (`node::handle()`, `runtime/node_handle.hpp`),
a `{slot, generation}` reference into one process-wide node registry that reads as empty once the node is destroyed, even after a later node reuses its pool slot or address.

The renderer sees a scene's meshes, lights and cameras only through **render extraction** (`runtime/render_extraction.hpp`):
`runtime::extract_render_proxies(scene_manager&)`, run in the scheduler's `render_extract` stage once per rendered frame, after every update and right before the renderer, walks each scene's
- `light_component`,
- `irradiance_volume_component` (a box of baked irradiance probes at its node, `baked`, read by `load_irradiance_volume`,
  or, `dynamic`, of probes the renderer updates on the GPU as the scene and its lights change, over its box and spacing, `rendering_engine/lighting/dynamic_irradiance.hpp`;
  Lua's `node:irradiance_volume()`),
- `reflection_probe_component` (a local reflection probe at its node:
  its box, blend distance, intensity and priority, captured again whenever the node moves, the box changes or `capture()` asks, or never with a `baked_capture`,
  a `.probe.ktx2` asset whose levels the renderer takes in its place and `save_capture` writes from the probe's current capture, Lua's `node:reflection_probe()` reaching both),
- `camera_component`,
- `decal_component`,
- `fluid_component` (`"fluid"`: a grid fluid at its node, its simulation, look, four sources and four obstacles, `rendering_engine/volumes/fluid_simulation.hpp`, which hands the renderer the whole steps of its time step the frame's game time adds up to while it plays, and `play`, `pause` and `reset`; Lua's `node:fluid()`),
- `hair_component` (`"hair"`: strand hair at its node, the strands of a model's line primitives or a groom's, read by `load_hair_strands` and shared while held, how its guides move and up to eight capsule colliders each in the space of a node it names, `rendering_engine/hair/hair_simulation.hpp`; it hands the renderer the whole steps its time step the frame's game time adds up to while it plays, each guide's frame, its node's times its root's skinning by the palette of the node's `mesh_component` on a skinned scalp, so the strands follow a turning head, a jump past its `teleport_distance` in one frame putting the hair back at rest, and `play`, `pause` and `reset`; its look, the fibres' `color` and `roughness`, the strands' `width_scale`, the `card_error` its far cards draw with and whether it `casts_shadows`, `rendering_engine/hair/hair_renderer.hpp`; Lua's `node:hair()`),
- `volume_component` (`"volume"`: a sparse volume at its node, a NanoVDB file's grids read by `load_volume` and shared while held, `rendering_engine/volumes/volume.hpp`; Lua's `node:volume()`),
- `particle_component` (a particle effect playing from its node: its `.particles.json`, loaded by `load_particle_effect` and shared while held, the textures and meshes its emitters name,
  a spawner per emitter, which the engine's `particles` system in the `update` stage moves on by the frame's game time, and the effect's parameters;
  `play`, `stop`, `clear`, `is_alive` and `set_parameter`, from C++ or through Lua's `node:particles()`),
- `mesh_component` (with the baked lightmap it may be drawn with, `lightmap`, a `.lightmap.ktx2` asset loaded by `load_lightmap` and shared while held, and where its lightmap UVs lie in it,
  `lightmap_scale_offset`),
- `renderable_component`,
- `animated_instances_component` (a GPU-animated crowd, its records written only when a copy, the node or the render origin changed),
- `terrain_component`
- `scatter_component` (procedural placement, `"scatter"`: copies of a mesh scattered over the terrain on its node or the nearest above by a rule, `assets/scatter.hpp`, one instanced draw,
  the cells a brush stroke reached placed again in the frame of the stroke, or baked placements read from a `.scatter` file that `bake` writes)
- `crowd_display_component` (`"crowd_display"`: the engine's crowd agents, of an archetype or of all, drawn by their distance from the active camera, `runtime/crowd/display_bands.hpp`: an instanced mesh near, a lighter one farther and a card turned to the camera farther still, each band one instanced draw, every frame;
  with a `near_model` and its `near_animation` texture, the near agents GPU-skinned copies of the model through an `animated_instances_component` of its own, each playing the gait of its `near_gaits` nearest its speed at the rate that keeps its feet with the ground, cross-fading as it changes gait, `runtime/crowd/gaits.hpp`)
- `foliage_component`
- `water_component`
- `ui_element_component` pools and has each write its proxy in the scene's `render_world`
  — a terrain's tiles picked from the active camera every frame (`rendering_engine::terrain_renderer`, the terrain extracted after the cameras);
  a foliage layer's plants (a `.foliage.json` description's types, read from a `.foliage` file or scattered by its rules over the node's terrain,
  and painted and erased by a tool's brush, `foliage_component::paint` / `erase`, over the terrain or the colliders below, then written back with `save`)
  drawn as one instanced draw per cell of a type within its draw distance, at the level of detail the cell's distance from the active camera calls for
  (its far level a billboard, a card facing the camera, where the layer says so) and swaying in the component's wind
  (`rendering_engine::foliage_renderer`, the layer extracted after the terrains, which it stands on);
  a water surface's grid, a lake placed by its node and an ocean around the active camera (`rendering_engine::water_renderer`, extracted after the cameras too),
  whose height and normal over a world point `water_component::surface_at` and `height_at` (Lua's `node:water()`) find on the CPU at the simulation's clock,
  the game time the fixed steps have reached (`core::time::fixed_time`), as the water material draws them at the time the frame blends the bodies' poses at;
  a light's, camera's or decal's settings, and a particle effect's spawns, controls and world matrices this frame and last, every frame;
  a pose (from the node's world matrix, for a camera composed with the component's `offset`), relative to the render world's origin (`runtime/render_space.hpp`), only when the node's world-matrix stamp (`node::world_version`) or the origin moved (`runtime::render_pose_stamp`);
  a `renderable_component`'s `rendering_engine::mesh_source` description, with an instanced source's changed instance records and draw arguments, only when the source's revision moved;
  a skinned mesh's joint palette, which `animator_component` hands the `mesh_component` (`set_joint_matrices`), only when a new one was set;
  and a `ui_element_component`'s `rendering_engine::ui_element` quads only when the element's revision moved.
  The components own their settings objects (`rendering_engine::light`, `rendering_engine::camera`) or what they draw (a `mesh_asset` and a material,
  a `mesh_source` or a `ui_element`) and a proxy handle, never a render object with a transform:
  they create the proxy in `on_attach`, destroy it in `on_destroy`, and follow the node's active state in `on_active_changed` (a light or camera is disabled and enabled again;
  a mesh or UI proxy is destroyed and created again, last), so a proxy's order in the world — and a UI element's paint order — is the order those hooks ran in.
  Right after the extraction, the same stage has the tools finish their frame (`runtime::tool::end_frame`):
  an editor draws its light and camera gizmos from the proxies just written, and the physics wireframe from the physics world, through the immediate-mode debug-draw functions.

`runtime::behavior` is game logic attached through a `behavior_component`
— one per node, holding any number of behaviours, native and Lua alike, which `runtime::add_behavior` adds to and which run on their node in the order they were added
— with `on_enable`/`on_start`/`on_fixed_update`/`on_update`/`on_disable`/`on_destroy` lifecycle hooks;
both update hooks take seconds of game time and run in hierarchy order (every loaded scene in turn, depth-first, parents before children), whatever order the behaviours were attached in.
A structural change from inside a hook — destroying a node, removing a component, reparenting, enabling or disabling a subtree
— must go through the scene's deferred commands (`destroy_node`, `defer_remove_component<C>`, `defer_reparent`, `defer_set_active`),
which the scheduler applies (`scene::apply_deferred`, through `scene_manager::apply_deferred`) after every fixed step and after the update, so a node destroyed in `on_fixed_update` is gone,
rigid body included, before the next fixed step;
the immediate APIs refuse otherwise.
Creating a node and adding components and a behaviour to it is not deferred:
a hook can spawn a projectile with `scene::create_node` and `add_component` / `add_behavior` in one call (only replacing a component a node already has is refused there);
what a hook adds first runs on the next walk, and a node created during a walk is linked under its parent at the next drain.

`runtime::scene_manager` loads, unloads, enables and updates every scene (the persistent one plus whatever else is loaded, tool scenes among them:
a tool's own, or the scenes an editor edits while copies of them play, which a single load, a lookup by name, the active role and the save games pass by, `scene_manager::set_tool_scene`),
and loads a scene file without blocking a frame (`load_async`, `runtime/scene_loading.cpp`: the file read on the I/O thread, parsed on the job pool, the asset files its text names read on the I/O thread, then instantiated on the main thread as `load_scene` does, by the engine's `scene_loads` system;
the `runtime::scene_load` it returns reports the files read of the files to read and ends with the scene or the reason, naming the file; Lua's `scenes.load_async`);
`runtime/scene_serializer.hpp` (`save_scene`, `load_scene`) saves and loads a scene or a subtree as JSON — scene files and prefabs, format version 4, reading versions 1 to 3 by migrating them;
a scene file is whole or **split**, one object file per top-level node with its subtree (`<scene>.objects/<guid>.object.json`, `assets/scene_objects.hpp`), named by a GUID the node keeps (`node::object_id`) and placed among its siblings by a fractional order,
so edits to different objects never touch the same file: `load_scene` joins the object files and remembers the form (`scene::source_split`), and `save_scene` writes the scene's form, rewriting only the object files whose text changed and deleting those of removed objects, or converts it (`save_scene(scene, path, scene_layout)`);
a split scene loads in part, only the objects a set of GUIDs names (`load_scene_objects`), and the scene holds the rest back (`scene::held_back_objects`): `load_held_back_objects` loads some of them in later, each placed among the objects by its saved order, `hold_back_objects` unloads loaded ones, and a save leaves the held-back objects' files as they are, so an editor works on a region of a large world's objects;
a prefab instance (`instantiate_prefab`, or a scene file's prefab entry) stays linked to its prefab file
— `prefab_instance_component` on its root, `prefab_node_component` on each node from the prefab (`runtime/components/prefab_instance_component.hpp`)
— and saves as the prefab's reference plus the properties its nodes override, so a load picks up every change to the prefab that the instance does not override;
an asset reference whose file is in the scene's asset database (`engine_services::asset_database`) is written with the file's GUID beside its path,
and a load retargets it to wherever that GUID is now (`runtime::referenced_guid`, `retarget_reference` in `runtime/scene_assets.hpp`), so renaming or moving an asset does not break a scene;
`load_scene` also takes a scene file's GUID, and `load_scene_reference` either;
a scene loaded from a file remembers it (`scene::source_path`), which is where saving writes it back by default (`default_scene_path`);
a mesh reference names the mesh by its asset-cache key, and a load rebuilds a procedural shape from the key alone when no cache holds it (`assets::mesh_generators::generate_from_cache_key`);
a mesh's material is a description, `"standard"`, `"phong"`, `"basic"` or `"graph"`:
an instance of a material graph's template, named by the graph's path under `shaders/` or its GUID, whose template registers the first time a load names it,
with a field for each of the graph's parameters, texture slots and keywords of its own (`runtime::graph_material_description`, `acquire_graph_material` in `runtime/scene_assets.hpp`);
or `"eye"` and `"eye_occlusion"`, an eyeball and the shell over it (`rendering_engine/materials/eye_material.hpp`), by their look's settings and maps, whose templates register the first time a load names them;
an object type with fields beyond its own (`type_info::instance_fields`) is read and written with them (`type_info::extra_fields_of`);

**save games** (`runtime/save_game.hpp`, `runtime::save_games`, owned as `engine::saves`) save the loaded levels as a difference against their level files:
`load_scene` records what the level gave each node a `save_component` (`"save"`, `runtime/components/save_component.hpp`) marks (`mark_save_baseline`),
and a save carries, for those nodes, the pose, the active flag and the fields of each component and behaviour whose type opts in (`type_builder::saved`:
`rigidbody`, `lua_behavior`) where they differ, the marked nodes since destroyed, the marked nodes spawned since (saved whole),
each script's `on_save` state, and the game's own named sections, with a format version and the game's data version for its own migrations;
slots are files under `saves/<project>` in the user's preference directory, written and read on the I/O thread (`core::async_io::write`) and finished between frames,
each ending in a `runtime::save_finished` on the event bus;
Lua reaches them through the `saves` table;

`REFLECT_TYPES()` and `runtime::type_builder<T>` (`runtime/reflection.hpp`;
`registry.register_component<C>("name")` / `register_behavior<B>("name")`) let a component or behaviour declare the fields a scene file should carry;
the engine's own types are registered by `runtime::default_type_registry` when it is first used (`register_component_types`, `register_lua_behavior`),
because a `REFLECT_TYPES()` block is a static initialiser, which the linker drops with any object of a static library that nothing references.

`runtime::physics::world` (`runtime/physics/`) wraps Jolt Physics, stepped at the fixed rate in the scheduler's `physics` stage;
Jolt is built in double precision (`DOUBLE_PRECISION`), and the world takes and reports positions in doubles (body poses and their interpolation, query origins and hits, contact points, ragdoll part poses, forces at a point, soft-body particles relative to a double origin, buoyancy), so a body 100 km out behaves as one at the origin;
Jolt runs its jobs on the engine's `core::job_pool` (a `JPH::JobSystemWithBarrier` over it, handed to `world::init`) and starts no threads of its own;
a `character_controller_component` walks its node through the same world as a character on Jolt's `CharacterVirtual` (slopes, steps, ground detection, pushing and being pushed, moving platforms),
moved each fixed step before the bodies are simulated;
a `heightfield` collider is the surface of its node's `terrain_component` (a Jolt `HeightFieldShape`, the splat map's holes cut out),
whose samples a brush the terrain applies (`terrain_component::apply_brush`, which a tool calls, rebuilding the tiles it reaches, and `save`,
which writes the edited maps back to their files) change at the next step (`edited_since`);
a foliage layer's plants of the types with a `collision` collide as upright capsules, a static compound body per cell of the layer's grid
(`runtime::physics::instance_collider_state`, built at the next step after the layer places them, which a query reports as the layer's node and which report no collision events);
a collider names a physics material (`runtime::physics::physics_material`, `runtime/physics/physics_material.hpp`, loaded from a `.physmat.json` asset by `load_material` and shared while held,
or made in code) whose friction and restitution combine with the other body's by the combine modes the two name, set on each body and read by Jolt's combine callbacks, and every body,
trigger and character is on one of 32 collision layers, whose names and pair matrix (`runtime::physics::collision_layers`,
`runtime/physics/physics_layers.hpp`) the engine reads from the `physics` settings section (`runtime/physics/physics_settings.hpp`,
so a project's `settings` sets them) into the world (`world::set_layers`), carried in each body's Jolt object layer, so the broad phase, the triggers and the characters' sweeps all filter by it;
the world's queries — `raycast`, `sphere_cast`, `box_cast`, `capsule_cast`, `overlap_sphere`, `overlap_box`, `overlap_capsule`
— select by a mask of the same layers, a raycast can pass through the bodies of given nodes, and Lua reaches them through the `physics` table;
a `joint_component` ties its node's body to a connected node's body, or to the world, with one of Jolt's constraints (fixed, hinge, slider, distance, cone, six-DOF;
limits, soft limits and motors), made once both bodies are in the simulation and taken out with either, from frames taken when it is first made,
the connected node named by the nearest node of that name above the joint's or given directly by node.

A **ragdoll** is the physics asset of a skeleton (`assets/ragdoll.hpp`, a `.ragdoll.json` file) resolved against it into a `ragdoll_definition` (`runtime/physics/ragdoll.hpp`:
its parts in joint order, each with its shape, mass and the frame of the cone or hinge joint to its parent part), which the world builds as a body per part from a `ragdoll_state` (`physics_body.hpp`):
kinematic, following its targets;
simulated, limp;
or powered, each part's motor driving it to its target relative to its parent part's, the root part pinned to its target when asked.
A `ragdoll_component` (`"ragdoll"`, `runtime/components/ragdoll_component.hpp`) lays one over the skeleton of the animator on its node:
before each step it takes its targets from the animator's latest pose (`animator_component::animated_model_pose`, `model_to_world`);
limp or powered, it poses the skeleton from its bodies through the animator's pose override (`animator_component::set_pose_override`),
and switched back to kinematic it blends from the pose it left back to the animation over the seconds `set_mode` names;
`recover` stands the character up where the ragdoll lies, moving the node above the skeleton's top joint (a character controller's) upright onto the ground under it, facing the way the ragdoll faces,
and blends back.
**Physical animation**: a profile of the asset (`set_profile`) drives each part on its own (`physics::ragdoll_state::drives`, resolved per part or per region by `resolve_ragdoll_profile`): kinematic parts follow the animation while powered ones hold it with motors of their own strength and damping,
the model showing each part's body by its own blend (`animator_component::set_pose_override`'s per-joint weights), eased over a blend time when the profile changes;
`hit` pushes the part nearest a point and weakens it and its neighbours, recovering along a curve (`hit_weakness`);
with the asset's balance, a character playing a profile goes limp when its centre of mass leaves the ground between its feet by a margin or its root part tilts past a limit (`balance_lost`), and once it has lain at rest it recovers and takes its profile up again (`balance_state`).
Lua reaches it through `node:ragdoll()`.
A **soft body** (`runtime/physics/soft_body.hpp`) is a mesh of particles the world simulates with Jolt's soft bodies (`runtime/physics/soft_body_simulation.cpp`, the second unit that includes Jolt):
built from a `soft_body_state` whose `soft_body_mesh` holds the welded triangles at rest and which particles are pinned,
held together by edge, shear and bend constraints (and a pressure, for a closed mesh), each free particle kept within its rest distance of the nearest pinned one;
before each step its pinned particles move to where its owner's world matrix puts them and the wind pushes its triangles, and after it the state reports every particle in world space.
A `soft_body_component` (`"soft_body"`, `runtime/components/soft_body_component.hpp`) makes its node's procedural mesh one (welded with `physics::weld`, the side `pin` names pinned with `pin_side`:
a flag's edge on its pole, a curtain's on its rail)
and, every rendered frame after the behaviours, hands the node's `mesh_component` the particles blended between the last two steps, with normals and tangents and, double-sided, a back face
(`mesh_component::set_deformed_mesh`);
Lua reaches it through `node:soft_body()`.
**Cloth on a character** is a skinned soft body: a `soft_body_mesh` with skin weights and a max distance per particle,
which the world skins with the state's joint matrices each step through Jolt's skinned constraints
(a particle of max distance 0 follows the skin, the others swing within their distance of it, kept off what they cover by a back stop).
A `soft_body_component` with a `skin_joint` binds its mesh, where it lies, to that joint of the animator on its node or above it (or on a child of one of those)
and hands the world the joint's matrix each fixed step (`on_fixed_update`), its pinned side held on the joint and the rest free up to `skin_max_distance` at the far side,
so a cape rides on its wearer's chest and streams out behind;
`set_mesh_data` gives it a mesh made in code in place of the mesh component's procedural shape.

A `vehicle_component` (`"vehicle"`, `runtime/components/vehicle_component.hpp`) makes its node's dynamic body a wheeled vehicle on Jolt's vehicle constraint, from pairs of wheels on axles.
Its settings (`runtime::physics::vehicle_settings`) hold each axle's wheels, suspension, steering, brakes, anti-roll bar and whether it is driven,
and the engine, the automatic or manual gearbox and the differentials.
The world makes the vehicle at the first step where the body is in the simulation, and again on any change of its settings.
Before each step it hands the vehicle its input (throttle, steering, brake, handbrake and, with the manual gearbox, the gear);
after each it reports the speed, the engine's speed, the gear and each wheel, and poses the child nodes the axles name as their wheels.
Lua sets the input and reads how the vehicle drives through its component methods (`set_input`, `forward_speed`, `wheel`, ...).

**Buoyancy**: a `buoyancy_component` (`"buoyancy"`, Lua's `node:buoyancy()`) floats its node's dynamic rigidbody on the water surfaces of its scene:
a box of its size stands for the body, cut into eight cells, each lifted by the weight of the water its share under the highest surface over it displaces, at that water's density,
and dragged against its velocity (`runtime/physics/buoyancy.hpp`, device-free);
it applies them each fixed step, before the physics step, at the pose the last step left the body in (`rigidbody_component::simulated_pose`), which the node's interpolated pose trails,
as forces that keep the body awake until it has stayed still for `buoyancy_component::settle_steps` fixed steps and then no longer do (`rigidbody_component::add_force_at`'s `wake`),
so a body come to rest falls asleep at its draft rather than at the turn of a bob, and it leaves a sleeping body asleep while the water under it stays as it was.

**Destruction**: a `destructible_component` (`"destructible"`, `runtime/components/destructible_component.hpp`: its fracture,
a `.fracture.json` asset loaded by `load_fracture` — the cooked pieces in cooked content, else fractured as it loads (`assets/fracture.hpp`) — and shared while held, the contact impulse that breaks it,
its pieces' density, lifetime and burst speed) breaks its node when a contact meets it with at least that impulse (`physics::collision_event::impulse`,
the closing speed along the normal times the pair's reduced mass, which Lua's collision hooks take as their fourth argument) or when game code breaks it (`break_apart`,
Lua's `node:destructible():break_at`);
the engine's `runtime::debris_pool` (`runtime/debris_pool.hpp`, `engine::debris`, `engine_services::debris`), in its `debris` system after the step,
disables the node and puts in its place a node per piece, a convex-hull collider and a dynamic rigidbody drawn with the node's material, thrown by the blow, and takes each back after its lifetime,
or sooner beyond its budget of pieces (`set_max_pieces`, 256 by default), disabled and kept for the next break of the same fracture.

`runtime::navigation::world` (`runtime/navigation/`, owned as `engine::navigation`,
with the engine's physics) builds a tiled navigation mesh with Recast from the colliders of the scene a `navmesh_component` (`"navmesh"`) is in (a `heightfield` collider's terrain surface among them, its holes left out), and its `nav_link_component`s (`"nav_link"`,
off-mesh links), builds again only the tiles a moved, added or removed collider or link touches (a door closing),
answers path queries (`find_path`, `nearest_point`, `raycast`) with Detour and steers the `nav_agent_component`s (`"nav_agent"`) as a DetourCrowd crowd, placing their nodes;
the ground inside a `nav_area_component`'s box (`"nav_area"`) and a link are of the area they name, whose cost and flags the `navigation` settings section gives (`runtime/navigation/navigation_settings.hpp`: its flags, its areas in id order and its agent types),
and a query or an agent takes a `query_filter` (the agent type whose mesh it walks, the flags it keeps or leaves out, the costs it puts on areas), so a path takes a road over a shorter swamp and a door lets one kind of agent through and not another;
the mesh is built for the `navmesh_component`'s agent and once more for each agent type of the settings, from the same geometry with that type's sizes;
a `nav_volume_component` (`"nav_volume"`: a box about its node, a voxel size, an agent radius and a baked `.navvolume`) makes the space in its box a navigation volume, a sparse voxel octree of the free space around the same colliders (`assets/nav_volume.hpp`), built again when the colliders in its box change and taken from its bake while the bake's signature matches;
`find_flying_path` finds a path through it, over and around what is in the way, and a `nav_agent` that is `flying` leaves the crowd and flies its path to its destination;
Recast and Detour work in floats, so the mesh is built and baked relative to an origin in doubles, the point of a 1024 m grid nearest the `navmesh_component`'s node (`world::origin_near`, zero near the world's origin), and the queries and the agents take and give world positions in doubles;
in tools builds it draws the mesh, its links and the agents' paths (`set_debug_draw`);
Lua reaches it through the `navigation` table and an agent's component methods.
a full build takes a tile from the engine's derived data cache when it holds one of the same signature, settings and tiling (`world::set_derived_data_cache`, `tiles_cached`; tools builds over loose content);
`world::bake` gives the mesh as a baked mesh (`assets/navmesh_data.hpp`),
which Lua's `navigation.bake(path)` and the command line's `--bake-navmesh <file>` (at the end of the run, `diagnostics.bake_navmesh`;
`--bake-navmesh-check` compares instead of writing, an error when the file is out of date, since the same scene bakes to the same bytes) write as a `.navmesh` file;
a `navmesh_component` whose `baked` field names one (read from its cooked file in cooked content) hands it to the world,
whose full build takes each baked tile whose signature still matches the scene's geometry in place of building it, and warns once, naming the scene, when it builds any.
In a streamed world (the `navmesh_component` in the world's persistent level) the mesh is built from the loaded cells' colliders as well, over tiles planned on the cells' boxes (`world::set_cell_provider`, which the engine fills from `world_streamer`):
a tile comes into the mesh as the cells it lies in load, from the bake while its signature matches, and goes as one of them unloads;
an agent on a tile that went stands out of the crowd (`nav_agent_component::on_unloaded_ground`) until it returns;
`--bake-navmesh` loads the cells that are out (with the parts of the data layers that are in) and builds the whole mesh before it bakes, so the same world bakes the same bytes, and bakes the world's coarse graph beside the tiles (`assets::navmesh::coarse_graph`: the regions its cells make, the portals where the mesh crosses between two and the cost of walking between two portals of a region);
a path to unloaded ground is planned over that graph and walked over the loaded mesh to the farthest portal of the route it reaches through loaded regions (each link of the graph naming the region it runs through), then planned again as cells stream in and out, so an agent sent there arrives once its destination's cell loads, and `world::plan_path` (Lua's `navigation.plan_path`) says how much of a path is walked over loaded ground (`detailed`) and that it ends at unloaded ground (without a graph it goes to the loaded ground nearest the destination);
in tools builds the debug drawing shows the graph's portals and links.

**Networking** (`runtime/networking.hpp`, with the engine's networking):
the engine's `network_hub` (`engine::network`, `engine_services::network`) makes the servers and clients a game opens on the network transport (`core/net/transport.hpp`;
Lua's `net.host` and `net.join`) with the project's `networking` settings — the key they share (`networking.key`, 64 hexadecimal digits;
a fixed development key, with a warning, without one), the timeout and the conditions simulated on what each sends (`networking.simulate_latency_ms`, `simulate_jitter_ms`, `simulate_loss_percent`,
`simulate_duplicate_percent`, `--net-latency`, `--net-jitter`, `--net-loss`, `--net-duplicates`) — holds them weakly (their owner closes them by letting go;
`quit` closes the rest), updates them every frame on its own clock, and sums their traffic into `network_totals`, which it records as profiler counters (`net.sent_kbps`, `net.received_kbps`,
`net.rtt_ms`, `net.packet_loss_percent`, `net.connections`) and `--stats-out` writes as each line's `network` object.

**Replication** (`runtime/replication/`, namespace `runtime::replication`, with the engine's networking): a `replicated_component` (`"replicated"`:
the `properties` replicated, `position`, `rotation`, `scale`, `active` and `<type>.<field>` of a component or behaviour of the node, `script.<property>` for its Lua script's,
read and written through reflection by `read_property` and `write_property`;
its `authority`, `server`, `owner` or `predicted`;
the `owner`'s client id;
a `priority`;
a `relevancy` distance;
whether a client `interpolate`s it; the `hit_radius` lag-compensated hit tests test it as) marks a node for replication.
A `server_replicator` over a server gives each such node of its scene a network id and, `replication_settings::rate_hz` times a second,
sends each client an unreliable snapshot of the relevant nodes that changed since the state that client acknowledged, each as the values that differ from it (`replication_codec.hpp`:
a byte writer and reader with variable-length integers, field values with their kind, `encode_delta` and `decode_delta` against a baseline);
a node's first entry says how to make it, an instance of its prefab (spawned at run time) or the node of the same save key in the client's scene (placed by the level),
with its owner and authority, and a node destroyed or out of relevancy is named removed until acknowledged.
Each snapshot holds at most its share of `bytes_per_second`, the nodes waiting longest times their priority going first, so a client's bandwidth stays bounded;
a node that did not change costs nothing.
A `client_replicator` over a client makes the nodes it lacks, writes their properties (showing position and rotation as they were at its `view_time`, the newest server time it can have heard of, from the time each snapshot carries, less two snapshots and 25 ms, interpolated between the snapshots around it),
makes a dynamic rigidbody kinematic, removes the nodes named removed (destroying a spawned one, deactivating one of its scene), and acknowledges each snapshot with a bit mask of the 32 before it;
it sends the properties of the nodes it owns with owner authority, which the server takes from that owner only and sends to the rest.
Their messages start with two bytes of their own, and each takes its side's through the transport's `message_filter`, so the game's `receive` never sees them;
the hub updates the replicators it was given (`network_hub::replicate`, held weakly) after its servers and clients.
**Prediction:** a node of `predicted` authority moves by a simulation both sides share (`replicator::set_simulation`, a function of the node, an input's field values and a step); its owning client hands each fixed step's input to `client_replicator::input`, which runs it at once and sends it to the server with the ones the server has not acknowledged (up to `max_inputs_sent`), the server runs each once, in order, from the owner only and no faster than real time (half a second of slack; others are acknowledged unrun), and each snapshot of the node to its owner carries the last input run, which the client reconciles to (the server's state, then the inputs after it run again), counting the corrections that moved it.
**Lag compensation:** a server keeps a second (`max_rewind`) of the positions of the nodes with a `hit_radius`, `position_at` reads one at a past server time and `raycast_at` tests a ray against their spheres as they were then, so a shot sent with the client's `view_time` hits what that client saw.

**Remote calls** go each way on the channel the caller picks (`server_replicator::call` to one client or all, `client_replicator::call` to the server): a name,
the node it is about by network id (none for 0) and up to 16 field values, queued for `receive_call` with the sender's client id (0 for the server) and the node where this side has it;
what a call may do is the receiver's to decide.
A replicator whose scene is unloaded does nothing more (`scene_loaded`).
The project's `networking.replication_rate_hz` and `networking.replication_bytes_per_second` are the rate and budget the hub hands out (`network_hub::replication`).
Lua's `net.replicate(server_or_client, scene, {rate_hz, bytes_per_second})` makes a replicator (`net_replicator`: `call`, `receive`, `node`, `id`, `stats`, `open`, `close`, with `simulate`, `input`, `view_time` and `set_interpolation_delay` for prediction and `time`, `position_at` and `raycast_at` for lag compensation;
a client's `parent` option, `client_replicator::set_spawn_parent`, is what the nodes it spawns go under), and `<alpha/networking.hpp>` gives native code `alpha::replication` and the component.

**Sequences** (`runtime/components/sequence_player_component.hpp`): a `sequence_player_component` (`"sequence_player"`:
its `.sequence.json`, read with `load_sequence`, `autoplay`, `loop` and `speed`) plays a sequence (`assets/sequence.hpp`) on the nodes of its scene the tracks name,
advanced by the engine's `sequences` system every frame of game time after the scripts' updates:
it poses the transform, active and camera tracks at its time,
a camera key raising the camera node it names to `sequence_camera_priority` with a cut and putting the one before back (every one goes back when it stops, finishes or is destroyed),
and fires the animation, audio, dialogue and event keys its time passes, an event key as a `sequence_event` on the event bus, which the scripts hear as the event it names;
`play`, `pause`, `stop` and `seek` drive it (from Lua too), and `pose_sequence` poses a sequence at a time without playing it, for a tool.

**Behaviour trees** (`runtime/ai/`, namespace `runtime::ai`):
a `behavior_tree_component` (`"behavior_tree"`) runs a tree asset (`assets/behavior_tree.hpp`, a `.btree.json` read with `ai::load_behavior_tree`,
shared while held) on its node through a `tree_instance` of its own (`behavior_tree.hpp`),
which the engine's `behavior_trees` system ticks every frame of game time, before the navigation steps the agents the trees send:
composites, decorators and leaves answer running, success or failure from the root down, a node that ran and is not reached again is stopped (its task's `stop`),
and the tree's `blackboard` (`blackboard.hpp`: booleans, numbers, strings, vectors and nodes by handle, starting from the asset's defaults) is what its leaves share with gameplay;
a leaf runs a task or condition registered in C++ (`ai::register_task`, `ai::register_condition`, into `ai::leaf_registry`, from which a game module library's registrations are dropped as it unloads,
and a reload makes the trees' tasks of its code again from the next build's;
the built-in `set`, `clear`, `log`, `run_query` (an environment query's best candidate under a key), `use_smart_object` (a smart object's slot claimed, walked to, used and released), `move_to` (a `nav_agent` to a blackboard position or node, with the engine's physics),
`is_set` and `compare`) or written in Lua (`runtime/scripting/script_leaf.hpp`, re-bound when its script reloads);
what a leaf asks of its own tree while it ticks (a halt, the tree replaced or disabled) happens as the tick ends;
a tree's live state, each node's last status, its running path and its blackboard, is what a tool reads (`tree_instance::node_states`, `active_path`, `board`);
Lua reaches a tree through its component's methods and the `blackboard` handle.

**State trees** (`runtime/ai/state_tree.hpp`):
a `state_tree_component` (`"state_tree"`) runs a state tree asset (`assets/state_tree.hpp`, a `.statetree.json` read with `ai::load_state_tree`, shared while held) on its node through a `state_tree_instance` of its own,
which the engine's `state_trees` system ticks every frame of game time, beside the behaviour trees:
it selects from the root down to a leaf state, each the first child whose enter conditions hold, runs the evaluators and then the tasks along the active path,
and takes the first transition that fires, the leaf's first (on success, failure, a condition, an event sent with `send_event`, or a delay), exiting the old states leaf first and entering the new ones root first;
its tasks, conditions and evaluators are the behaviour trees' leaves, registered in C++ or written in Lua, handed a `task_context` whose `state_tree` is the instance;
its live state, the active path, the time in the leaf state and the blackboard, is what a tool reads;
Lua reaches it through its component's methods (`send_event`, `state`, `blackboard`, ...).

**Utility AI** (`runtime/ai/utility.hpp`): an option carries a `utility` object (`assets/utility.hpp`: a weight and considerations, each an input
— a blackboard number, the distance to a blackboard node or position, a perception value, or a function registered with `ai::register_utility_input`
— normalised over a range and mapped through a response curve, an easing or a keyed curve),
scored as the product of its considerations' answers, compensated for how many there are, times its weight (`ai::score_option`);
a behaviour tree's `utility_selector` runs its best child and a state tree state with `"selection": "utility"` selects its best child state, again on every tick,
both choosing through a `ai::utility_selection`, which keeps the choice until a rival leads it by more than the hysteresis and not within the cooldown;
each scored node's or state's last score is in its tree's live state (`node_state::score`, `state_tree_instance::state_scores`), for a tool;
a `.utility.json` asset (`assets/utility_asset.hpp`: options, each an action leaf with a weight and considerations) reads as a behaviour tree of a `utility_selector` over its actions, which `ai::load_behavior_tree` loads and a `behavior_tree_component` runs;
game code scores options of its own with `ai::score_options` and `ai::best_option`, and Lua with `ai.score`, its inputs written in Lua with `ai.register_input`.

**The AI recorder** (`runtime/ai/ai_recorder.hpp`, tools builds): `ai::ai_recorder`, owned as `engine::ai_recorder` (`engine_services::ai_recorder`, null outside tools builds), keeps what each agent did over the last `diagnostics.ai_record_seconds` of game time (30 by default), oldest frames dropped first:
its `ai_recorder` system, after the navigation, captures every node with a behaviour tree, a state tree, a perception component or a navigation agent in the enabled scenes
— the tree's active path, its nodes' statuses and its blackboard, the state tree's active states, the target perception sees, the agent's destination and the path to it
— as the changes since the frame before (`ai::agent_delta`), with the lines and shapes of the frame (what perception saw, lost and heard, an environment query's answer and candidates, a smart object's claim, use and release, the `log` task, Lua's `ai.log`, `ai::record_log` and `ai::record_shape`), each part of a category switched on and off;
`ai::ai_recording::frame_of` rebuilds any frame kept, `to_json` and `from_json` write and read it, and `--ai-record <file>` (`diagnostics.ai_record`) writes the run's as it ends, for a tool to scrub through.

**Environment queries** (`runtime/ai/env_query.hpp`): an `.envquery.json` asset (`assets/env_query.hpp`, read with `ai::load_env_query`, shared while held) generates candidates around a context
— a grid, rings, points of the navigation mesh (`navigation::world::sample_points`), the nodes carrying a component or the offered slots of smart objects
— and its tests (distance, path length and reachability, direction, a physics line of sight, overlap) filter them and score them by weight and normalisation;
`ai::query_system`, owned as `engine::queries` (`engine_services::queries`), runs a query for a node (`run`, `run_now`), its contexts resolved as it starts from the names it is handed or the node's behaviour tree (or else state tree) blackboard,
and its `env_queries` system, after the trees, spends a budget of tests a frame over the queue (`set_tests_per_update`), so a query spreads over frames and answers what it would at once,
then calls each finished query's callback with the best candidate or the sorted list;
a query whose owner is destroyed is dropped without its callback, and every one before the Lua state closes;
in tools builds it draws each finished query's candidates coloured by score (`set_debug_draw`).
A tree runs one with its built-in `run_query` task, Lua with `ai.query(path, owner, callback)`.

**Smart objects** (`runtime/ai/smart_objects.hpp`): a node with a `smart_object_component` (`"smart_object"`: tags, enabled, a cooldown) offers agents actions at its slots,
the nodes at or under it with a `smart_object_slot_component` (`"smart_object_slot"`: actions, tags and the enter, loop and exit animations its user plays), each where its user stands and facing the way it faces (`runtime/components/smart_object_component.hpp`), so a tool places a slot as it places any node;
`ai::smart_objects`, owned as `engine::smart_objects` (`engine_services::smart_objects`), finds the offered slots by action and tags within a radius, the nearest first (and an environment query's `smart_objects` generator does),
claims, uses and releases them, one claim a slot, emitting each as a `smart_object_event` on the event bus, which the object's scripts hear as their `on_smart_object_use` hook,
and its `smart_objects` system, after the trees, releases the claims whose user, slot or object went (a streamed cell unloading with them) and in tools builds draws the slots (`set_debug_draw`);
a tree uses one with its built-in `use_smart_object` task (claim, walk with the `nav_agent`, face, enter, loop, exit, release), Lua through the `smart_objects` table.

**Perception** (`runtime/ai/perception.hpp`, with the engine's physics):
`ai::perception_world`, owned as `engine::perception` (`engine_services::perception`), updates every `perception_component` (`"perception"`) in its `perception` system, before the trees:
sight looks from its eye along its node's forward axis, within its range and field of view, at the `perceivable_component` (`"perceivable"`) nodes of every enabled scene,
each seen when a physics raycast on its sight layers, passing through the bodies of the seer's and the target's hierarchies, reaches it, the seers' looks spread over their interval;
hearing takes the noises gameplay made since the last update (`perception_world::emit_noise`, Lua's `perception.noise`;
at most `ai::max_noises` wait) within their radius and its hearing range, with what made them;
it remembers a lost target and a noise for its memory, and writes the nearest target, where it last saw one,
where it heard one and what made the noise into its node's behaviour tree blackboard (or, without one, its state tree's) under the keys its settings name, each only when it perceives anew (a look that sees a target, a noise heard),
so a tree may clear one;
in tools builds it draws the cones of view and hearing (`set_debug_draw`).

**Mass crowds** (`runtime/crowd/crowd_world.hpp`, namespace `runtime::crowd`): `crowd::crowd_world`, owned as `engine::crowds` (`engine_services::crowds`, `<alpha/crowd.hpp>`, Lua's `crowd` table), keeps thousands of agents outside the scene graph, as packed arrays of their positions (in doubles), velocities, goals, lanes, levels of detail and archetypes;
an archetype (`crowd::archetype`) is what its agents share, a radius, a top speed, an acceleration and an arrival radius, and an agent is a `crowd::agent_handle`, a slot and a generation that reads as gone once the agent is despawned, which moves the last agent into its place;
an agent goes straight to a goal, along a lane or down a flow field:
the lanes (`crowd/lane_network.hpp`) are Catmull-Rom splines with a width its agents spread across and a speed limit, each leading into every lane that starts near its end, a junction, through which an agent goes on into one chosen by its slot, made in code or by the `crowd_lane_component`s (`"crowd_lane"`: points about its node, a width and a speed limit) of the enabled scenes, which the crowd follows as they move, change and go (`sync_lanes`);
a flow field (`crowd/flow_field.hpp`) points every cell of a grid of walkable and blocked cells at its neighbour nearest one goal, a grid of the game's own or, with the engine's physics, the navigation mesh's (`grid_from_navigation`, `crowd/crowd_navigation.hpp`), so a thousand agents going to one place each read a direction instead of each finding a path;
its `crowd` system, after the navigation, takes the scenes' lanes and moves each agent on game time, at up to its archetype's speed and acceleration, slowing to stop where it is going, pushed away from its neighbours through a spatial hash over the ground and then moved apart from those it overlaps over a few passes, so agents keep their radii apart (`avoidance_settings`), in batches on the job pool, each agent's new state from the state every agent had before alone, so the same agents, goals and steps give the same state whatever the number of workers;
each agent is simulated at a level of detail the crowd sets from its distance to the nearest viewer (the players' pawns, else the active camera; `lod_settings`), with a margin against flicker: a full one moves every update and avoids, a reduced one every few updates by the time they let pass, without avoiding, and a minimal one rarer still, only along a lane;
an agent near a viewer is promoted (`promote`, or by the distances of `promotion_settings`) to a full node of the active scene, its archetype's prefab or a plain node with a `crowd_agent_component` naming it, with the engine's physics a `nav_agent` sent where it was going, and its archetype's behaviour tree, which finds that place under `crowd_goal`; the agent follows its node, and demoted (`demote`) takes up the node's place and goes on its way;
`agents_within` answers the agents within a radius in handle order;
a `crowd_display_component` draws the agents (see the render extraction above);
in tools builds its `crowd_debug` system draws the lanes, their junctions, the flow fields and the levels of detail's bands around each viewer, each agent marked in its level's colour, and a display draws its bands around the camera (`set_debug_draw`).

**The gameplay framework** (`runtime/gameplay/`, namespace `runtime::gameplay`, owned as `engine::gameplay`, `engine_services::gameplay`, Lua's `gameplay` table, `<alpha/gameplay.hpp>`):
`game_framework` runs one **game mode**, chosen each frame in the `input` stage as the active node with a `game_mode_component` (`"game_mode"`:
its pawn prefab and its number of players) in the latest loaded scene that has one (tool scenes aside),
else the project's `gameplay.game_mode` (a registered behaviour's name or a Lua script, put on a node the framework makes in the persistent scene), else the default rules;
a mode is a `game_rules` (`game_mode.hpp`: `on_game_start`, `on_game_end`, `can_possess`, `on_possessed`, `on_unpossessed`, `choose_spawn_point`, `make_pawn`, `on_player_spawned`,
each with a default), natively a `game_mode` behaviour and in Lua the mode node's script, whose functions of those names stand in for the hooks it has (`runtime/scripting/script_game_rules.hpp`);
when the choice changes the old mode ends, the players let go of their pawns, the **game state** (`game_state`:
a phase, the game time since the mode started and a blackboard of values) starts afresh and the new mode starts.
Each **player controller** (`player_controller.hpp`, one per player, `gameplay.players` in the settings or the mode's own number) possesses at most one **pawn**,
a node with a `pawn_component` (`"pawn"`), and in each fixed step, before the behaviours' `on_fixed_update`, hands it the step's input actions its `input_map` names (two move axes,
two look axes and the actions);
a pawn with a `move_speed` walks itself by them, through its character controller where it has one, relative to the gameplay camera's heading, and turns to face its way at `turn_rate`,
while one without leaves its input to the scripts that read it;
the pawn whose `auto_possess` is a player's number is possessed as the mode starts, and a player still without a pawn is spawned when there is a pawn prefab.
A **spawn point** (`spawn_point_component`, `"spawn_point"`:
a player it is reserved for, a tag and whether it is enabled) is where `game_framework::spawn` places a new pawn at its world pose,
the mode choosing among them (by default the one reserved for the player, else the one used longest ago).
The **camera manager** (`camera_manager.hpp`) blends the view between camera nodes over a time along a `core::math::easing` curve (`set_view_target`;
a cut without a time), each frame after the world matrices settle, into an output camera of its own in the persistent scene (`gameplay_camera`, priority `camera_manager::default_priority`,
above a scene's cameras), disabled while there is no view target so the scene's cameras draw.

Physics, audio and Lua scripting are optional features of the build (`ALPHA_WITH_PHYSICS`, `ALPHA_WITH_AUDIO`, `ALPHA_WITH_SCRIPTING` from `<alpha/config.hpp>`;
root `CLAUDE.md`): without one, its directory, its components (`rigidbody`, `collider`, `character_controller`, `joint`, `ragdoll`, `destructible`, `soft_body`, `buoyancy`, `perception` and `perceivable`;
`audio_source`, `audio_listener` and `audio_event`), its systems, its Lua bindings and the engine's member for it are compiled out, and code that reaches one guards it with `#if`.

`runtime::animation` (`runtime/animation/`) holds `skeleton` and `animation_clip`, the CPU data and sampling behind skinned meshes and morph-target weights (a track's weight curves,
`blend_clip_weights`), which `animator_component` drives (advanced once per fixed step in `post_physics`, every animator on the job pool at once,
its pose sampled between the last two steps in the `animation` stage) and `runtime::instantiate_gltf` builds from an imported document's skins and animations
(`runtime::gltf_skeleton` and `runtime::gltf_clips` build them alone, the skeleton carrying the document's humanoid rig,
so `skeleton::find_joint` finds a joint by the humanoid bone it is when no joint has the name, and a graph naming `hips` or `left_foot` drives every rig that maps them);
and the **animation graph** (`animation_graph.hpp`: parameters, layers that override or add over the ones before them by weight, joint mask and morph-target mask (a layer's `morph_mask`, the targets it reaches on every mesh by a shape of the face rig or a target's name, whatever its joint mask),
each a state machine whose states play a clip, a 1D or 2D blend space or a motion database (motion matching, below) and whose transitions cross-fade or inertialize on conditions, exit times and interruption rules, read from a `.animgraph.json` asset,
which the asset database gives a GUID and the cook copies, with `load_animation_graph` or, by path or GUID, `load_animation_graph_reference`),
which a character plays through a `graph_instance` of its own (`graph_instance.hpp`: its parameter values and its layers' states, evaluated into a local pose and morph-target weights):
an inertialized transition (`transition_blend::inertialize`) plays the state it enters alone at once and decays the difference of the pose that showed, and of its velocity, by a quintic over its duration
(`inertialization.hpp`, `graph_instance::inertialize` for code that replaces the pose itself, Lua's animator `inertialize`);
`animator_component::set_graph` puts one in place of the animator's clip layers, evaluated at each fixed step and blended between the last two evaluations at render time,
its parameters set from C++ through `animator_component::graph()` and from Lua through the animator's `set_graph`, `set_float`, `set_trigger`, ... methods;
the transitions a step's graphs took are emitted after every animator has advanced, on the main thread, as `runtime::animation_transition_event`s on the event bus,
which a script on the animator's node hears as its `on_animation_state` hook (`runtime::advance_animators`, the engine's `animation_step` system);
a graph with **root motion** (`root_motion_settings`: a joint, the translation and yaw to take, the up axis) measures each step how far that joint moved over the clips it played, through every blend,
cross-fade and layer, holds the joint in place in the pose, and the animator hands the movement to a target node (`animator_component::set_root_motion_target`,
Lua's `set_root_motion`) as it applies it right after the step, in its transform or as the walk of its `character_controller_component`;
**inverse kinematics** (`ik.hpp`: two-bone, look-at and FABRIK solvers on a local pose) runs as the graph's last step,
its solvers (`ik_setting`) turning joints towards targets in the skeleton's model space that the animator hands it before each step on the main thread (`animator_component::prepare_ik`,
run by `advance_animators`): world positions or nodes game code names (`set_ik_target`, Lua's `set_ik_target`),
and, for a two-bone chain that stands on the ground, foot placement, which casts a ray down through the physics world under the foot, moves it by how far that ground lies from the character's floor,
lays it along the slope and lowers the pelvis for the lowest foot (`foot_placement_settings`);
**full-body IK** (`full_body_ik.hpp`) solves the graph's `full_body` solvers together, after the others, as effectors on any joints (a position, an optional rotation, a weight eased over the solver's `blend_time`):
a position-based solve over the chains from the effectors up to the pelvis that keeps every bone's length, moves the pelvis and spine by their stiffness and holds each joint to the cone or hinge of the skeleton's ragdoll asset where the graph names one (`full_body_ik_settings`),
in a fixed number of passes, and a full-body foot that stands on the ground takes its target from foot placement with the pelvis left to the solve.

**Faces** (`face.hpp`): a model whose meta maps the face rig (`assets/face_rig.hpp`: ARKit's 52 shapes onto its morph targets, its jaw and eyes onto its joints) gives its skeleton the map, and `animator_component::set_face` gives the animator a face asset's expressions (`assets/face_asset.hpp`, `load_face_asset`; Lua's animator `set_face`),
a `face_state` easing each one to the weight `set_expression` asks over the seconds it asks, at the fixed step (Lua's `set_expression(name, weight, seconds)`);
`apply` blends the shapes' weights between the last two steps, adds them over the weights the clips or the graph give each bound mesh's morph targets, through the targets the mesh's names resolve the face rig to, and turns the jaw and eyes over the pose by them (`face_joint_turn`);
a spoken line adds its visemes' poses over the expressions (`lip_sync.hpp`: `play_line` with a viseme track, `play_line_estimated` with a line's audio, `set_line_time` to follow its voice, each viseme rising and falling over a few hundredths of a second, so the sounds blend into one another).

**Animation textures** (`animation_textures.hpp`): `load_animation_texture` loads a `.animtex.json` source's baked texture (`assets/animation_texture.hpp`: a model's clips as its joint palette, or its skinned vertices, a row a frame, for the vertex stage of a GPU-animated crowd), the cooked file in cooked content, else baked from the model it names as it loads, shared while held.

**GPU-animated crowds** (`runtime/components/animated_instances_component.hpp`): an `animated_instances_component` (`"animated_instances"`: its `model`, its `animation` texture baked from it, the `mesh` node drawn, `near_count`, `near_distance`, `release_distance` and `casts_shadow`) draws many copies of one skinned model as one GPU-animated instanced draw per skinned primitive (`rendering_engine/animated_instances.hpp`), each placed under its node and playing its own clip of the texture at a speed, looping or held, cross-fading on a switch, by one animation time the component advances in its `on_update` on game time, so a copy that keeps playing is never written again;
the nearest `near_count` copies within `near_distance` of the active camera (or `set_viewer`'s point) are handed to full characters, the model instantiated in a pool of hidden nodes spawned at the scene's root at the deferred commands (so a clone of the crowd's node copies none), each placed where its copy stands and its animator playing the same clip from the same time (`animator_component::seek`), with each clip's drift taken off the skin's root joint as it samples when the texture was baked in place (`animator_component::set_root_drift`), so the pose does not pop, and handed back, with the clip and time its animator plays then, beyond `release_distance`;
the render extraction writes its draws (`extract`), and C++ (`<alpha/components.hpp>`) and Lua (`node:get_component("animated_instances")`: `add`, `play`, `set_speed`, `set_placement`, `time`, `clip`, `character`, ...) place the copies and switch their clips.

**Motion matching** (`motion_matching.hpp`): a graph state whose motion is a `motion_matching` one plays the frames of a motion database (`assets/motion_database.hpp`) in place of a clip,
one clip of it at a time, and every `search_interval` seconds, or when its clip runs out of frames, measures the frame playing, puts the trajectory it is asked to follow in place of the frame's own,
searches the database (its clips held to the state's `tags` and `exclude`, carrying on cheaper by `switch_cost`) and jumps to the best frame, inertialized over `blend_time`,
a mirrored frame posed, and its root motion measured, through the skeleton's `pose_mirror` (each joint as its counterpart on the other side, by the humanoid rig or the joints' names);
the animator loads the database the graph names (`load_motion_database`: the cooked table in cooked content, else the `.motiondb.json` source built from its model on the job pool, shared while held)
and, before each step, hands the graph the trajectory in the frame of the database's root on the ground: the world points `set_trajectory` gave,
or the one a `trajectory_spring` predicts (critically damped springs on the velocity and the facing) from the velocity `set_desired_velocity` asks for,
else from the velocity a character controller on its node walks at while its root motion does not walk it;
Lua's animator `set_desired_velocity` and `set_trajectory` reach them.

**Animation warping** (`warping.hpp`, a graph's `warping`: the parameters that drive it, the pelvis, feet and spine joints, the axes and limits): the graph's pose bent after its layers and inertialization, before its IK, so a character moves at a speed or an angle its clips were not recorded at without its feet sliding;
stride warping scales each foot's offset from the pelvis along the direction of motion by the speed parameter over the speed the root motion moves at, lowers the pelvis for the longer stride and places each leg by the two-bone solver,
and orientation warping turns the pelvis and the legs by the direction parameter's angle and the spine back by as much, so the upper body keeps facing where the character faces;
root motion is scaled and turned with them, so a root-motion character moves as the warped legs walk, and a motion matching state is warped as a clip's is.

**Distance matching** (`distance_matching.hpp`, a state's `distance_matching`: the parameter and its mode): a clip state played by distance instead of time, through the clip's distance curve, how far its root (the graph's root motion joint) has travelled over the ground by each moment, built as the graph is set;
a `stop` state stands where the clip has as far left to travel as the parameter says, the distance to a mark, playing on by time with the distance pulling it ahead, so a root-motion stop lands on its mark;
a `start` state stands where the clip has travelled as far as the parameter says, the distance gameplay has moved the character since it set off.

**Rig graphs** (`rig_graph.hpp`, a `.rig.json` asset the asset database gives a GUID and the cook copies, read with `load_rig_graph` or, by path or GUID, `load_rig_graph_reference`): procedural motion as data, a list of nodes run in order over the pose
— forward kinematics (getting, setting and turning joints in model or local space), the two-bone, look-at, FABRIK and full-body solvers, constraints (aim, parent, copy position, rotation or scale, limit), maths on scalars and vectors and spring bones (a chain of particles pulled towards the pose, swung by gravity, kept out of collision spheres and at their bones' lengths, their state kept per animator from step to step in the skeleton's model space, carried by how that space moves in the world, so a tail lags behind a turn and settles) —
whose operands are literals, the rig's inputs (scalars, model-space vectors, and points a world position gives), earlier nodes' outputs or the animation graph's parameters;
`animator_component::set_rig` runs one through a `rig_instance` of its own after its graph's evaluation, at each step on the job pool, its point inputs taken into the skeleton's model space and its springs handed where that space lies in the world before the step on the main thread (`prepare_rig`, run by `advance_animators`),
and writes the joints it moves to their bound nodes as the clips' are; Lua's animator `set_rig` and `set_rig_input` reach it.

**Retargeting** (`retarget.hpp`): a `retargeter` plays one skeleton's poses and clips on another of other proportions, joint names and joint axes through the humanoid rig both map,
each shared bone turned in the target's model space by the turn its source bone makes from its bind pose, seen through the turn from the source's bind frame onto the target's,
the hips moved as the source's scaled by the ratio of the hips' heights, and with `plant_feet` each leg turned by two-bone IK so its foot goes where the source's foot goes, scaled the same way,
so a planted foot stays planted on legs of any length;
a retargeted clip is sampled at the source's keys and at least `sample_rate` times a second and keeps its name, duration and events.
`animator_component::retarget_clips` adds a model's clips through it, and Lua's animator `retarget` takes a model asset for it.

**Clip events** (`animation_clip::events`: a time, a name and a data string, footsteps and hits, authored in the model's meta, `assets/model_animation.hpp`, and carried by the cooked model)
fire once each time a playhead crosses them, across loops, backwards and through blends and cross-fades
(a blend space's heaviest child alone, each state or clip layer with its share of the weight; `animation_clip::collect_events`, `graph_instance::events`, `animator_component::events`),
emitted after the step's transitions as `runtime::animation_clip_event`s, which a script on the animator's node hears as its `on_animation_event` hook.

The **update level of detail** (`update_lod.hpp`, the `animation` settings section, off by default, and an animator's own `set_update_lod`)
advances an animator far from the views every second, fourth or eighth step and one no view sees every eighth
(`animation::update_interval`, measured in `advance_animators` on the box of the meshes its skins are bound to against its scene's cameras),
the step it advances on covering the time the skipped ones let pass, so its clip events and root motion are kept, its pose held between two updates
(`animator_component::pace`, `update_interval`, `update_count`).

Lua 5.4 is embedded through sol2 under `runtime/scripting/`: `runtime::lua_behavior` is an ordinary `behavior` whose hooks forward to a script loaded through the VFS.

**Lightmap baking** (`runtime/lighting_bake.hpp`): `runtime::bake_lighting(scene, options)` gathers the scene's effectively active, still (no rigid body other than a static one, character controller,
navigation agent or animator on the node or above it, the HLOD build's rule),
opaque meshes outside prefab instances that draw a primitive of a model with lightmap UVs,
reads their geometry again from the model as a tools build's loose import gives it (no mesh keeps a CPU copy),
lays them out as squares of a set of lightmaps (each at least the resolution its UVs were unwrapped for),
finds the surface point of each texel they cover, has the GPU trace the indirect light arriving there (`rendering_engine::lightmap_baker`:
the scene's directional, point, spot and area lights bounced off those meshes, their emission and the sky, the scene's environment probe's cube where it has one, else its ambient light;
the lit materials add the direct light at run time), writes the lightmaps under the content root (denoised, dilated and with their levels, `assets/lightmap_bake.hpp`;
every page finished before any file is touched, moved in over the page it replaces, which is kept aside until the bake and its scene file are done and put back when they fail;
a mesh left out that still names a page of the same name loses it, and stale pages of a larger earlier bake go last) and gives each mesh its lightmap and the scale and offset of its square,
and bakes every active `irradiance_volume_component` (`"irradiance_volume"`, `runtime/components/irradiance_volume_component.hpp`:
a box at its node and a probe spacing) with the same tracer, each probe's light and its distances to the surfaces around it,
into a `.irradiance.ktx2` asset (`assets/irradiance_volume.hpp`) the component lights with, staged and put back with the pages,
which the render extraction writes into the render world for the draws without a lightmap;
`runtime::lighting_bake_job` runs the same bake a step at a time (`start`, then `step` with a time budget, traced a dispatch at a time, `cancel`),
holding the baked nodes by handle and finding their components again before it writes, so a tool keeps drawing frames, shows the progress and stops a bake,
which then leaves every file and component as it was, and `bake_lighting` runs a job to its end;
Lua's `scene:bake_lighting{...}` (blocking, with its progress logged) and the command line's `--bake-lighting <dir>` reach it,
the latter baking the startup scene before the first frame and writing only the lightmap and volume fields into its file (`write_baked_lightmaps`),
and the same scene, options and seed write the same files on the same device, driver and build configuration.

`runtime::instantiate_gltf` (`runtime/gltf_instantiate.hpp`) spawns nodes and components from an imported glTF model: the CPU document plus the meshes and materials uploaded from it.

**Content chunks** (`runtime/content_chunks.hpp`): `runtime::content_chunks`, owned as `engine::content` (`engine_services::content`), holds the project's chunks (`project_info::chunks`, `assets/content_chunks.hpp`):
at `init`, once the content root is mounted and scanned, it mounts every chunk installed beside it (`content.<chunk>` or `content.<chunk>.apak`) that the player owns and whose requirements it mounted, in the project's order, above the content root, and merges its manifest into the asset database (`assets::asset_database::merge_cooked`);
`mount` mounts one later and emits `runtime::chunk_mounted` on the event bus (Lua's `"chunk_mounted"`);
ownership is a `runtime::content_entitlements` a platform plugin installs (`set_entitlements`; every installed chunk owned without one);
over loose content every chunk is in the content root, installed and mounted.
Content patches (`alpha_cook --patch-against`, `assets/content_patches.hpp`) beside a cooked root mount above it in version order: the base content's as the content root is mounted, before the asset database scans the top one's manifest (`content_chunks::patch_base`), a chunk's as it mounts, a patch for another version than the content is at refused with the reason logged;
the version the base content is at, patched, is `content_chunks::version` and `runtime::content_version()` (`alpha::content_version()`, Lua's `content.version()`), which the log and the crash reports name.
Lua reaches it as the `content` table, and `<alpha/assets.hpp>` gives native code `alpha::content_chunks`.

**Localisation** (`runtime/localization.hpp`): `runtime::localization`, owned as `engine::localization` (`engine_services::localization`),
holds the text of every string table the asset database lists (`assets/string_table.hpp`;
the cooked form in cooked content), read at `init`, and the locale shown, from the `localization` settings section (`locale`: `--locale`, `ALPHAENGINE_LOCALE`;
`default_locale`, `en` by default: `--default-locale`, `ALPHAENGINE_DEFAULT_LOCALE`);
`text(key)` answers in the current locale, then its parent locales (`pt-br`, then `pt`), then the default locale, then with the key itself, logged once;
`set_locale` gives every label whose `ui_element_component` names a text key (`set_text_key`, `apply_text_key`;
a UI document's `text_key`, Lua's `text_key`, which a label made with one is laid out with from the start, and which setting a Lua label's `text` clears) its text in the new locale, in every scene,
then emits `runtime::locale_changed` on the event bus (Lua's `"locale_changed"`);
a new default locale or a table added does the same, without the event.
Lua reaches it as the `localization` table.

**World streaming** (`runtime/world_streaming.hpp`): `runtime::world_streamer`, owned as `engine::world` (`engine_services::world`), streams a world (`assets/world_layout.hpp`, a `.world.json` asset:
a persistent level, grids and cells, each a scene file named by GUID or path with its box, in doubles, on one grid) around its sources, each grid on its own:
the nodes with a `streaming_source_component` (`"streaming_source"`: its `radius`, `activation_radius` and `priority`) in every loaded scene,
the node-less sources game code adds (`world_streamer::add_source`, `move_source`, `remove_source`; Lua's `world.add_source`), which outlive the world and are not saved,
and, where the world's `streaming.camera_radius` asks for it, the active camera as the last frame drew it;
`load_world` loads the persistent level as an additive scene, and each update reads a cell's scene file on the I/O thread once its box comes within a source's reach on its grid
(the grid's `loading_range`, or the source's radius on a grid without one: a coarse grid of buildings seen from afar beside a fine one of props),
nearest first and no more than its grid's `max_loaded_cells` loaded or loading at once, parses it on the job pool (`scene_document::parse`),
instantiates it on the main thread as an additive scene named `world:<cell>`, and unloads a loaded cell, or drops one on its way in,
once every source is further than its reach and the world's `unload_margin` from it;
a cell is `activated` (enabled: it runs and draws) within a source's activation reach (its grid's `activation_range`, else the source's `activation_radius`, else its loading reach)
and otherwise `loaded` and disabled (`scene_manager::set_enabled`), drawing its HLOD meanwhile, enabled as a source comes within that reach and disabled again past it and the margin,
so a ring of cells around the player waits ready without running;
each cell takes the highest priority of the sources within reach of it, and at a grid's cell limit the wanted cells go in that order, then nearest first,
a cell within reach taking the place of the grid's cell kept farthest outside every reach by the margin alone, then of a cell only sources of lower priority reach;
unloads and instantiations each run their first every update and more while the grid's work this update has taken less than its `budget_ms`;
a cell whose file cannot be read or parsed fails, logged, until the world loads again;
a cell whose scene a single-mode load elsewhere took streams in again, and the world ends when such a load takes its persistent level;
while no streaming source exists the cells stay as they are;
a world the cook gave HLODs (`assets/hlod_build.hpp`) draws a cell's HLOD scene, loaded the same way as `world:hlod:<cell>`,
while the cell is not loaded and a source is within the world's `hlod_distance` of it, no more than the world's `max_loaded_hlods` at once,
reads and parses it ahead while the cell is loaded but beyond every radius and swaps it in the update the cell unloads, unloads it in the update the cell comes in, and gives it no source path,
so a save game leaves it out;
a world the cook gave coarser levels (`hlod_levels`, `hlod_nodes`) also draws the HLOD of 2^level x 2^level cells as `world:hlod<level>:<index>`: from the coarsest level down, a node stands for its region beyond the level below's distance with no cell under it activated or within activation reach and the margin and otherwise opens into the level below (as one that failed to load does), a cell under an opened level 1 node drawing its own HLOD whatever its distance, so once loaded every region within the coarsest level's distance is drawn by exactly one thing and nothing is drawn twice (a node gives way to a cell activated under it at once), and what stands for a region stays until what replaces it is loaded;
a cell loaded but disabled draws its HLOD whatever its distance;
a cell unloads keeping what its nodes a `save_component` marks differ from its file, in a save game's difference form (`runtime::capture_scene_state`, `runtime/scene_state.hpp`),
and loads again with it applied (`apply_scene_state`), so what a player changed in a cell persists while the game runs, and loading the same world file again keeps it;
a save game holds the loaded world (its file, or its layout, with the difference of its persistent level and of every cell that has one, each with the game data version it was written in,
`world_streamer::capture_state`) in place of its persistent level and cells as levels, and a restore reads that world before it changes anything (`prepare_restore`),
then streams it again with those differences (`restore`).
A world's data layers each have a state, their initial one until `world_streamer::set_layer_state` (Lua's `world.set_layer`) sets another:
a cell's part of a set of layers streams with the cell as `world:<cell>:<layers>`, in while every layer of the set is `loaded` or `activated`, enabled while the cell is activated and every layer is `activated`,
unloaded, keeping what it holds as a cell does, with the cell or once a layer is `unloaded`;
once a layer set anew has settled, `runtime::data_layer_streamed` goes on the event bus (Lua's `"data_layer_streamed"`), and a save game holds every layer's state.
That main-thread work runs in the `"world_streaming"` profiler zone,
whose time and cell counts, in all and grid by grid, `world_streamer::stats` holds and a `--stats-out` line carries as its `world` object while a world is loaded;
it streams from loose content or a cooked archive alike.
Tools read the layout and every cell's state (`world_streamer::layout`, `cells`), and Lua does through the `world` table.
A world is edited as one scene when it names its `objects` (`assets/world_partition.hpp`): each object's root carries a `world_object_component` (`"world_object"`: its `grid`, or `always_loaded`, and the `data_layers` it belongs to),
and a partition — an editor's save, Lua's `world.partition(path)`, and the cook again — sorts the objects into the cells of their grids and the persistent level, which then stream as cells written one by one;
a streamed terrain is cut first into a tile per cell (`assets/terrain_tiles.hpp`), each a `terrain_component` of its own that loads and unloads with its cell, with its own heightfield collider (the rest of the terrain's object streams as one object, in the cell its root is in), its heightmap's apron giving the normals its neighbour gives along their shared edge (`terrain_component::set_apron`; saved with the ring around it), skirts along the edges it shares (`joined_edges`) hiding the cracks against a neighbour drawn at another level of detail, the tiles' levels picked by the same rule from the same leaf size, and its layers and a shared virtual albedo placed in the whole terrain's texture space (`source_size`, `source_offset`), and the scatters over it, on its root or each on a node of its own under it, carried into each tile with its share of the whole terrain's copies as baked placements;
a streamed foliage layer's plants are split among the cells the same way, each cell's `foliage_component` naming a `.foliage` file of the plants standing in it, which load and unload with the cell, their colliders with them.

`runtime::instantiate_ui` (`runtime/ui_instance.hpp`) builds a UI document's widgets (`rendering_engine/ui/document.hpp`, read with `load_ui_document`) as nodes under a node,
one per widget with its panel or label, and returns them by name (`ui_instance::find`, `element`), so a behaviour binds its callbacks to them right after;
Lua reaches it as `node:load_ui(path)`.
The document lives on in a `ui_document_component` (`"ui_document"`, `runtime/components/ui_document_component.hpp`) on that node: a `ui_document_state` per document, with the stylesheets it lists (read through the VFS, `load_ui_stylesheet`), a theme sheet
and each widget's classes, states and computed style;
a change of a class, a state or the theme (`ui_instance::add_class`, `set_state`, `set_theme`; Lua's `widget:add_class`, `widget:set_state`, `widget.disabled`, `ui:set_theme`) marks it,
and the render extraction restyles it before the UI elements are read, applying a style only to the widgets whose style changed (`apply_ui_style`: a panel's fill, image, border, corners and opacity, a label's colour, font and size, either's visibility),
its widget kinds expanded into their parts (`rendering_engine/ui/widgets.hpp`), each widget's value and events kept there too: `ui_instance::on`, `click`, `set_value` and `value` from C++, Lua's `widget:on(event, fn)`, `widget:click()` and `widget.value`, every event (`ui_event`: a click, a value changed) going to the widget's C++ handlers and then onto the event bus as a `ui_widget_event`, which the script host hands the Lua handlers;
**data binding** (`runtime/ui_binding.hpp`): a document takes a view model (`ui_instance::set_view_model`, Lua's `ui:set_view_model`), an object of a registered type in C++ (`make_view_model`, `reflected_view_model`, whose owner calls `notify` after a change) or a table `ui.view_model{...}` makes in Lua (a proxy whose writes, its nested tables' too, notify), and each widget's `bind` entries (`rendering_engine::ui::widget_binding`) name what a path of it drives, by name or dotted path: the `text` (through a format string, or as a text key), the `value`, `visible`, `disabled` and a `class` added while a flag holds (inverted where asked), and the `items` of a collection (`ui_view_model::count`, its elements `<path>.<n>` from 1): a list view's item count, or a group's, panel's or scroll view's rows, one per element, made from its first child (taken out of the document as the template, `take_row_templates`) and kept by the element's `key` field, so an insert, a removal or a move keeps every other row with its nodes and state (`reconcile_ui_rows`, `runtime/ui_instance.hpp`), each row's bindings reading its own element (`widget_entry::scope`; a path led by `/` reads the root); the restyle applies them before the layout whenever the model notified (`ui_document_state::update_bindings`), a two-way binding writes the player's change back (a slider moved, a toggle clicked, a text field typed in, `write_back`), and a path the model lacks is logged once, naming the document and the widget;
a rich label's prompts (`[action=jump]`) show player 0's binding of the device used last (`ui_prompts`, through `core::input::prompt`), and the pointer lays them out again when the input's prompt revision moves, so they follow a change of device and a rebind;
the engine's **screen stack** (`runtime::ui_screens`, `runtime/ui_screens.hpp`, `engine::ui_screens`, Lua's `ui.push_screen(path [, {modal = false}])` and `ui.pop_screen()`) pushes UI documents into the persistent scene over the game's UI: while a modal screen is the top modal one only it and the screens over it take the pointer and the focus (`ui_pointer::set_document_filter`), the focus under it is put away and given back when it is popped where the navigation moves then (`ui_pointer::restore_focus`: a world panel activated under it takes the focus, one left under it gives it up), and an input context of its own holds the game's actions but the UI's navigation (`core::input::push_context`, `remove_context`), while an overlay blocks nothing;
every pointer, wheel and key event first travels the widget tree as a `ui_input` (`runtime/ui_events.hpp`, `dispatch_ui_input`): to the topmost widget under the pointer (clips honoured), the one a press captured, or the focused text field, through a capture phase from the top-level widget down and a bubble phase back up, its listeners (`ui_instance::listen`, Lua's `widget:on` with an input event's name, the event lent to the call) able to stop it, prevent the widget's own reaction and capture the pointer; a finger is a pointer of its own (`core::finger_down`, read as pointer `finger + 1`); a press the UI takes (on a control, a scrolling view, a dialog, or a widget with a press listener) and the keys typed while a text field has the keyboard reach none of the game's input actions (`core::input::set_pointer_claim`, `set_key_claim`, which the pointer installs); then the engine's `ui_pointer` (`runtime/ui_pointer.hpp`, `engine::ui_pointer`) hears the mouse on the event bus and routes it to the topmost button, toggle or slider under it that is not disabled, by the UI proxies' paint order (`render_world::ui_element_position`), setting `:hover` and `:pressed`, clicking on a release over the pressed widget (a tab view's tab button selecting its page, a dropdown opening and its option selecting itself and closing it, any other press closing an open dropdown; an opening dropdown's options, an opening dialog and a tooltip as it shows have their elements' proxies made again, `ui_element_component::raise`, so they paint over everything), an open `dialog` holding the pointer from everything painted before it as its scrim, showing the tooltip of the widget the pointer rests on after `ui_pointer::tooltip_delay` seconds, and dragging a slider's value along its track, scrolling the topmost scroll or list view under it by the wheel or a drag, which keeps the speed it is let go at (`ui_document_state::scroll_by`, `tick`, run by the `ui_widgets` system in the input stage on real time, which also places every view's content and has each list row that shows another item emit `bind`), moving the **focus** (`ui_pointer::focus`, one widget at a time, any control that shows and is not disabled, in `:focus`) by the navigation actions it binds where the game has not (`ui_up`, `ui_down`, `ui_left`, `ui_right` on the arrows, the d-pad and the left stick, `ui_next` and `ui_previous` on Tab and the shoulders, `ui_submit` on Enter, Space and the south button, `ui_cancel` on Escape and the east button; rebindable as any action), polled each frame with a held direction repeating: by direction to the widget a style's `nav-up` / `nav-down` / `nav-left` / `nav-right` names or the nearest that way (`runtime/ui_navigation.hpp`, `navigate_rects`), a slider stepping its value instead, through the paint order (`focus_next`), pressing the focused widget (`submit`) and backing out of a dropdown or the focus (`cancel`), each heard first by the focused widget as a `navigate`, `submit` or `cancel` event, and from code through Lua's `ui.navigate`, `ui.submit`, `ui.cancel`, `ui.click` and `ui.focused`; giving the keyboard to a `text_field` it presses (its `:focus` state, the window's text input on, the input method's candidates placed at its caret, `ui_pointer::focus`, Lua's `widget:focus()`) and taking it on a press elsewhere or Escape, the focused field taking the typed text, the input method's composition and the editing keys (`ui_document_state::type_text`, `compose_text`, `edit_key`: Backspace, Delete, the arrows in the order the text is drawn, Home, End, Shift to select, Enter emitting `submit`, and Ctrl or Cmd with A, C, X, V, Z and Y through `core/clipboard.hpp`, which the engine backs with the system clipboard), a press placing its caret and a drag selecting, its caret blinking in `tick`, each change emitting `text_changed` (`ui_event::text`; Lua's `widget.text` and its handlers' first argument), while a Lua `on_click` goes to the topmost widget under the pointer that has one;
a document's **animations** (`rendering_engine/ui/ui_animation.hpp`: its own, and those `ui_instance::load_animations` adds from a `.uianim.json`) play through `ui_document_state::play` (`ui_instance::play`, Lua's `ui:play(name, {speed, reverse, loop, on_event, on_finished})`, `stop`, `is_playing`), one play an animation, moved on in its `tick` on real time (`advance_animations`), their handlers called once every play has moved, and the restyle writes their tracks' values over the styles shown, a finished play holding its last frame until it is stopped;
the process's **reduced motion** (`set_ui_reduced_motion`, `ui_reduced_motion`; Lua's `ui.set_reduced_motion`) sends every transition and play to its end at once, events and ends heard as they start;
a widget's style **transitions** (`rendering_engine/ui/transitions.hpp`) start when the restyle gives it a new style (`widget_entry::target`, the cascade's; `widget_entry::style`, the one shown, with the values in flight), move on in the document's `tick` on real time (`advance_transitions`, so a paused game's menu still animates) and are shown by the next restyle, which multiplies a dimmed opacity down the subtree, lays the document out again while a size, the padding or a transform moves, and places every rect through its widget's transform and its parents' (`rendering_engine/ui/widget_transform.hpp`), a label's text scaled with its box (`widget_entry::text_scale`);
the restyle lays it out again (`ui_document_state::restyle`) when its styles, the window's drawable, the UI's scale (the window's display scale, `platform::window::display_scale`, times `ui.scale`), the window's safe area (`platform::window::safe_area`, with `ui.safe_area_margin`) or a label's text changed, measuring each label's text and each image's aspect, and places each widget whose rect moved, a label in flow wrapping its text to its box.

A **world panel** (`runtime/components/ui_panel_component.hpp`, `"ui_panel"`: a document, the pixel size of its texture, its width in metres, its scale, lit or unlit, one- or two-sided, its background; Lua's `node:ui_panel()`) puts a UI document in the world: as it is attached it makes a render texture, a UI canvas over it (`rendering_engine::ui_canvas`), a quad standing in its node's Y-Z plane facing +X drawn with a standard material showing the texture (its emission, unlit, or its albedo, lit), and the document's widgets under a transient node beneath its node (`node::is_transient`, which a scene file, a prefab and `scene::clone` leave out, so the panel alone builds them) through `instantiate_ui` with a `ui_canvas_target`, so the document is laid out in the texture's pixels (`ui_document_state::canvas`, `layout_of`), its elements draw into the canvas (`ui_element_component::set_canvas`) and Lua's click and hover handlers pass it by; its fields are construct-only, and `rebuild` builds it again from its settings.
The pointer reaches a world panel through a camera's ray (`runtime/ui_world_pointer.hpp`, device-free and unit-tested: `camera_ray`, `screen_ray`, the ray of the camera whose view holds the point, an inset's or a split screen's own, else the active camera's, `hit_panel_quad`, `pick_world_panel`): where no screen widget takes a press at a point of the screen, the ray through it (or through the screen's centre, `ui_world_pointer_mode::crosshair`, Lua's `ui.set_world_pointer`) goes to the nearest panel it meets, and `ui_pointer` hands the point of the quad it meets, in the document's pixels, to that panel's documents alone as it hands the screen's points to the screen's, with focus, capture and the input dispatch, a press holding the pointer on the surface it began on (a panel's following the ray on its plane off the quad) and a modal screen holding the panels as it holds the screen's documents under it;
a ray in the world, a gaze's or a hand's, does the same (`ui_pointer::move_ray`, `press_ray`, `release_ray`; Lua's `ui.move_ray`, `ui.press_ray`, `ui.release_ray` and `ui.click_ray`), and an active panel (`ui_pointer::activate_panel`, Lua's `panel:activate()`) takes the focus and the navigation from the screen until a cancel with nothing focused on it leaves it.
**Accessibility** (`runtime/ui_accessibility.hpp`): the UI as meaning rather than quads, which a screen reader, a tool or a test reads, built device-free from the documents' state (`build_accessibility_tree`): a node per widget that means something, with its role by its kind (a button, a toggle's checkbox, a slider, a progress bar, a text field, a list and its rows, a tab view's tab list, tabs and shown page, a dropdown's combo box and, while open, its options, a dialog, a label's text, and a group or an image only where its document names it), its name (the document's `accessible_name`, else the text its label shows, as a script or a binding last set it, in the locale shown while it follows a text key; a text field's never its typed text but its text key's text or its placeholder, and a dropdown's its own text), its description (`accessible_description`, else its tooltip or a text field's placeholder where that is not its name), its value (a range's number, a toggle's checked state, a dropdown's option, a text field's text but a password's), its states (disabled, focused, selected, checked, expanded) and its bounds, a widget's own parts passed by and a hidden or inactive one left out with what is under it;
the focus order is the navigation's (the controls that take the focus, in paint order), each id a hash of the document's key and the widget's name, and the tree's `revision` a hash of all it holds, so it moves when, and only when, what a reader would be told changes;
`collect_accessibility_tree` gathers every document shown, without what a modal screen of the screen stack covers or an anchored document that is hidden, and Lua reads it as `ui.accessibility_tree()`.
An **anchored document** (`runtime/components/ui_anchor_component.hpp`, `"ui_anchor"`: a document, its box in points, the pivot of the box that stands on the point, the point's offset from the node in metres, how it scales with distance, hides and holds to the screen's edge, `runtime::ui_anchor_settings`, what hides it behind something and its fade; Lua's `node:ui_anchor()`) shows a UI document on the screen where its node is drawn, a nameplate, a health bar or an objective marker: its widgets are built under a transient node beneath its node through `instantiate_ui` with a `ui_anchor_target`, so the document is laid out in its box at the screen's UI scale (`layout_of`);
each drawn frame, in the render extraction before the documents are restyled, it projects its point through the active camera (`runtime::project_ui_anchor`, `runtime/ui_anchor.hpp`, device-free and unit-tested: behind the camera or past `max_distance` hidden, off the screen held at its edge with `clamp_to_edge`, scaled by `reference_distance` over the distance within its limits), with `occlusion` `physics` casts a ray from the camera's eye to the point that the bodies of its node and the nodes above it pass, and fades on real time towards its opacity, its `occluded_opacity` while a body blocks the ray;
the restyle then carries every rect, clip and mask of the document from its box onto the screen through the anchor's map (`runtime::ui_anchor_map`), laying it out again only when the map moved, and draws its elements at its opacity (`ui::element::set_opacity`), while the screen's pointer and focus pass it by as it is hidden.
**The screen-reader bridge** (`runtime/accessibility_bridge.hpp`): a `runtime::accessibility_bridge` is what a platform's screen reader plugs into (an AccessKit adapter) or a sink of what a reader would be told;
`runtime::accessibility_service`, owned as `engine::accessibility` (`engine_services::accessibility`), drives the bridges it holds in its `accessibility` system of the `render_extract` stage, after the proxies: it hands each what changed in the tree since the frame before (`accessibility_update`: the nodes added and changed, each with its parent's and children's ids, so a list that gains, loses or reorders a row is itself a changed node, the ids removed, the roots and the focused node; the whole tree first to a bridge added later; the bounds to the pixel), nothing while the revision stands still, its own tree already the new one while the bridges are called,
the announcements queued (`announce`, polite or assertive, at most `max_announcements` waiting while no frame is drawn; Lua's `accessibility.announce`) after its own of a move of the focus (`describe_accessibility_node`: the focused node's name, role, value and states),
and applies the actions the bridges' readers took (`take_actions`: a press clicks the widget, a focus focuses it through the UI's pointer, a value, an increment or a decrement moves a slider within its range from where it is, showing the menu opens a dropdown), doing nothing a frame without a bridge;
a game adds a reader of its own through `engine_services::accessibility` (`alpha::accessibility_bridge`, `<alpha/ui.hpp>`), on the main thread, which the service is bound to, a game module library's removed by what added it as it goes, since a bridge of the library's code holds a hot reload (`code_left_in_image`);
`accessibility.log` (`--accessibility-log`, `ALPHAENGINE_ACCESSIBILITY_LOG`) adds a bridge that writes it all to a file, frame by frame (`accessibility_log_bridge`), which a smoke run checks.

**Sound containers** (`runtime/sound_player.hpp`, with the engine's audio): `runtime::sound_player`, owned as `engine::sounds` (`engine_services::sounds`), plays sound containers (`assets/sound_container.hpp`) over the mixer,
each play an instance behind one handle: its tree's choices (`sound_selection`: seeded random picks, the step of a sequence, a switch's case, kept per container), its voices varied by the nodes above them,
a delayed node or a chained sequence's next child started in the `sound_containers` system of the audio stage, before the mixer's update, and each blended voice's gain following its parameter;
a spatial instance keeps its world position in doubles and hands its voices that position relative to the mix's origin, again whenever the origin moves;
a switch reads the instance's value, else the global one (`set_global_switch`, Lua's `audio.set_switch`);
it loads a container by path or GUID through the VFS, once while held, and the clips it names through the mixer.
An `audio_source_component` plays its `sound` in place of its clip, with its parameters and switches (`set_parameter`, `set_switch`), a sequence's audio key that names a `sound` plays it through the target's source,
and Lua plays one with `audio.play_sound`.
The sound player also loads audio graphs (`assets/audio_graph.hpp`), compiled once while held (`load_graph`), and makes an instance of one for a voice with its clips loaded (`instantiate_graph`);
an `audio_source_component` plays its `graph` in place of its clip and sound, its `set_parameter` reaching the graph's parameters and its `trigger` the graph's triggers, and Lua plays one with `audio.play_graph`.

**Interactive music** (`runtime/music_player.hpp`, with the engine's audio): `runtime::music_player`, owned as `engine::music` (`engine_services::music`), plays one piece of music (`assets/music.hpp`) at a time on the mixer's music bus,
scheduled on the mix's clock (`core::audio::mix_frame`): every stem of a segment starts on the same mix frame, the next segment is scheduled for the frame the last ends on a lookahead before the mix gets there,
and a state change (`set_state`) lands on the boundary its transition names, on the grid of the segment playing then, the old segment fading out or ending there and the new one, or a transition segment first, starting there;
a stem following a parameter (`set_parameter`) is turned up and down within its range, and a stinger (`play_stinger`) starts on the next beat or bar;
each beat and bar the mix reaches goes onto the event bus as a `music_beat` and a `music_bar`, which scripts hear as `"music_beat"` and `"music_bar"`;
it loads music by path or GUID through the VFS, once while held, and Lua reaches it as the `music` table.

**Dialogue** (`runtime/dialogue.hpp`, with the engine's audio): `runtime::dialogue_system`, owned as `engine::dialogue` (`engine_services::dialogue`), holds the lines of every dialogue file the asset database lists (`assets/dialogue.hpp`) and plays them on the mixer's voice bus, in no place or spoken from a node, on channels (`main`, `barks`, any a line names), one line at a time:
a line of a higher priority interrupts the channel's line, which fades out, one of an equal priority waits in the channel's queue, and one of a lower priority waits too unless it is droppable;
a line's audio is the first file of its pattern for the locale shown, the locales it falls back to and the default locale's that the asset database or the VFS holds, and a line with none is silent for its duration or its text's time;
each line that starts, ends or is cut short goes onto the event bus as a `dialogue_line_started` (its speaker's name and its text in the locale shown, sent again when the locale changes), `dialogue_line_finished` or `dialogue_line_interrupted`, which a subtitle shows and the scripts hear by those names;
Lua says one with `dialogue.say(id, {node = ...})`, and a sequence's `dialogue` track says its keys' lines.
**Lip sync** (`runtime/lip_sync.hpp`, with the engine's audio): `runtime::lip_sync_system`, owned as `engine::lip_sync`, hears each line start from a speaker node (the event carries the node, the audio's path, the voice and the clip) and has the first animator at or under that node play it on its face (`animator_component::play_line`, `runtime/animation/lip_sync.hpp`): the viseme track the cook wrote at the audio's path, `.visemes.json` in place of its extension (`assets/viseme_track.hpp`), else visemes estimated from the clip's samples, each eased in and out so neighbouring sounds blend;
each frame, in its `lip_sync` system after the dialogue, it hands the face the voice's place in the mixer (`core::audio::playback_position`), and the mouth eases back to rest when the line finishes or is cut short;
Lua plays a track on a face directly with the animator's `play_line(path)`.

**Rooms and portals** (`runtime/components/audio_room_component.hpp`, with the engine's audio): an `audio_room_component` (`"audio_room"`) makes its node a box of a room, a reverb zone of its box as well with its `reverb` on, and an `audio_portal_component` (`"audio_portal"`) a rectangle facing along its node's X axis joining the room in front of it to the room behind it, `open` from 0 (shut) to 1, which a door's script sets;
the audio stage's propagation sends a source in one room to the listener in another through them (above), and Lua reads where a source seems to come from (`apparent_position`, `propagated`, `propagation_weight`).

**Audio middleware** (`runtime/audio_middleware.hpp`, with the engine's audio): a plugin puts a sound engine such as FMOD Studio or Wwise in place of the engine's mixer by implementing `runtime::audio_middleware` (banks loaded through the VFS, event instances made, started, stopped, paused, released, given a volume, parameters and 3D attributes, global parameters, the listener, a per-frame update) and offering it by name from its registration function (`app::application::add_audio_middleware`);
the project's settings choose one (`audio_middleware.name`, `--audio-middleware`, `ALPHAENGINE_AUDIO_MIDDLEWARE`),
the application makes it and hands it over (`engine::set_audio_middleware`) before `init`,
which leaves the mixer's device closed and brings the middleware up once the content is mounted (`engine_services::audio_middleware`), falling back to the mixer with a warning when it cannot come up,
a name no plugin offers doing the same.
A game plays its events through an `audio_event_component` (`"audio_event"`: the `event`, by the middleware's name for it, its `volume`, whether it is `spatial`, `play_on_attach`,
`allow_fadeout` and its `parameters` as `name=value` pairs), one instance each, made at its first play, paused with its node and released with it;
Lua reaches it through `node:audio_event()` and the middleware through `audio.middleware()`, `audio.load_bank`, `audio.unload_bank` and `audio.set_parameter`.
Banks are assets of their own importer, `audio_bank` (`.bank`, `.bnk`, `.wem`), which the cook ships as they are.

## Frame lifecycle

`runtime::engine::tick()` runs once per iteration of the main loop:
it advances the clock (`core::time::perform_tick`, so this tick's deltas describe the frame about to run), runs the scheduler's frame (`scheduler::run_frame`),
then, unless the window is minimized, its `render_extract` stage (`scheduler::run_render_extract`) and the renderer, then, when `settings->diagnostics.frame_limit` is non-zero and reached,
requests quit (`core::quit_requested`), and finally hands the frame's buffered log lines to the sinks (`core::logging::flush`;
`engine::init` turns log buffering on for the frame loop and `engine::quit` turns it off).
The engine's systems (each named, with its order, in `runtime::engine_order`), stage by stage:

1. **`input`** — in tools builds first age the world's debug-draw list by the frame's game time, dropping what expired (`debug_draw::draw_list::advance`);
   pump OS and window events onto the bus (`platform::window::tick`), latch this frame's cursor motion (`core::input::end_frame`),
   deliver the events buffered since the last tick (`core::event_bus::flush`), move the UI documents' scroll and list views by their inertia and bind their rows (`ui_widgets`, real time), upload the asynchronous asset loads whose decode has finished (`asset_cache::pump`),
   and choose, start and advance the game mode (`gameplay::game_framework::update`, on game time).
2. **The fixed stage**, decoupled from the render rate: the frame's scaled delta feeds the accumulator, and for each fixed step it drains (zero, one or several per frame):
   **`scripts_fixed`** latches the step's input edges (`core::input::begin_step`),
   hands each player's input to the pawn it possesses (`gameplay::game_framework::feed_input`) and runs every scene's `on_fixed_update` hooks (`scene_manager::fixed_update`,
   so every enabled `behavior::on_fixed_update`, in hierarchy order);
   **`physics`** hands every ragdoll its targets from its animator's latest pose (`runtime::drive_ragdolls`) and steps the simulation (`runtime::physics::world::step`);
   **`post_physics`** breaks the destructible nodes the step's contacts broke and takes back the debris whose time is up (`runtime::debris_pool::update`, with the engine's physics),
   advances every animator by the step (on the job pool, one animator per job:
   its clips or its animation graph's evaluation; with the update LOD on, those due on this step) and then emits the transitions their graphs took and the clip events they crossed, then applies every scene's deferred commands and pending unloads (`scene_manager::apply_deferred`).
3. **`update`** — interpolate the simulated nodes between the last two steps (`runtime::physics::world::interpolate`) so they move smoothly at the render rate;
   in tools builds poll the scripts for hot reload, and once a second the files of the live UI documents and the stylesheets they cascade, restyling the documents in place when one changed (`ui_reload`, also while paused, `runtime/ui_reload.hpp`) and, when its port is set, serve the script debugger's client (`scripting.debugger_port`, the Debug Adapter Protocol,
   `runtime/scripting/script_debugger.hpp`);
   update every server and client the game opened (`network`, real time and also while paused, with the engine's networking: `runtime::network_hub::update`);
   spawn the glTF models pending in `instantiate_gltf_when_ready`;
   run every scene's `on_update` hooks (`scene_manager::update`: every enabled `behavior::on_update`, in hierarchy order, and any other component's `on_update`);
   advance every sequence player (`sequences`, game time);
   update what the AI agents see and hear (`perception`, game time, with the engine's physics), tick every behaviour tree (`behavior_trees`, game time) and every state tree (`state_trees`, game time)
   and release the smart objects' claims whose nodes went (`smart_objects`, game time) and run the environment queries' tests under their budget (`env_queries`, game time);
   build again the navigation mesh's tiles the geometry's changes touched and step the crowd of agents (`navigation`, game time),
   set the mass crowds' levels of detail, promote and demote their agents near the players and move the agents along their lanes, down their flow fields and towards their goals on the job pool, out of one another's way (`crowd`, game time),
   and in tools builds draw the crowds' lanes and flow fields (`crowd_debug`, also while paused);
   in tools builds record what the AI agents did on the frame (`ai_recorder`, game time),
   and in tools builds draw the mesh (`navigation_debug`, also while paused);
   apply the deferred commands again;
   then stream the world's cells (`world_streaming`, also while paused:
   `runtime::world_streamer::update`), move the asynchronous scene loads along (`scene_loads`, also while paused: `scene_manager::pump_loads`), run the scene loads scripts asked for (`scenes.load`, `script_scene_loads`, also while paused), finish the save games whose writes and reads are done
   — a written save renamed over its slot, a read one loaded (`save_games`, also while paused) — and a step of the Lua collector (`script_garbage`, also while paused;
   `script_host::garbage_step_kib`), or, on the first running frame after a scene load, a full collection of the Lua state (`scripting.collect_after_load`).
4. **`animation`** — every ragdoll that is limp, powered or blending back lays its bodies' pose over its animator's (`runtime::pose_ragdolls`),
   then every animator writes its pose, sampled between the last two fixed steps.
5. **`transform_propagation`** — every scene settles its world matrices (`scene_manager::propagate_transforms`),
   then the camera manager places the gameplay camera at its view, blended between camera nodes (`gameplay::game_framework::update_camera`).
6. **`audio`** — hand the listeners' and sources' settled poses to the mixer (`audio_poses`, `runtime::sync_audio_poses`), relative to the active listener, which the mix's origin follows (`core::audio::set_origin`), so its gains and pans keep their precision far from the world's origin,
   with each spatial source's facing and each one's velocity, measured from its movement over real time (`runtime::audio_velocity_tracker`, which the audio middleware's driver shares; an explicit one or a reset for a teleport through the components), for the mixer's Doppler,
   start the sound containers' delayed and chained voices and set their blended voices' gains (`sound_containers`, `runtime::sound_player::update`),
   schedule the music's next segments, set its stems' gains and emit the beats and bars the mix reached (`music`, `runtime::music_player::update`),
   end the spoken lines whose audio or time is done, start the next of each channel's queue and move the lines with their speakers (`dialogue`, `runtime::dialogue_system::update`, on real time),
   hand each speaking face its voice's place (`lip_sync`, `runtime::lip_sync_system::update`),
   then, with the engine's physics, muffle each playing spatial source by the bodies between it and the active listener (`audio_occlusion`, `runtime/components/audio_occlusion.hpp`:
   five rays, the direct one and four aimed off the source, on the source's occlusion layers and passing through the listener's and the source's own bodies and their parents',
   whose blocked share the source eases to and hands its voice as a gain and a low-pass cutoff, on real time),
   then place each playing spatial source in another room than the active listener by its path through the open portals between them (`audio_propagation`, `runtime::update_sound_propagation` in `runtime/components/audio_propagation.hpp`: the shortest way through at most four portals, hugging their openings, the voice played from towards the portal on the listener's side at the path's length, scaled by the portals' openness and low-passed by its bends, blended with the way through the wall muffled by the occlusion so the louder wins and a closing door fades it; tools builds draw the rooms, portals and paths),
   and set each bus's reverb from the reverb zones, and the rooms with a reverb, around the active listener (`audio_reverb_zones`, `runtime::reverb_zone_mixer` in `runtime/components/audio_reverb_zone_component.hpp`:
   each `audio_reverb_zone` counts fully inside its box or sphere and fades out across its blend distance, the zones that drive one bus are blended by those weights, fading to dry outside every zone,
   and one reverb effect on the bus's chain takes the blend, added the first time a zone names the bus and taken off once none does;
   a zone with an `impulse_response` is a recorded room instead, played by a convolution effect on its bus, the two heaviest rooms at once by their weights, so walking between two cross-fades them, a room new to the two taking a slot only once the room it replaces has fallen silent), then the time scale and the active listener's pose (`audio_sync`:
   `core::audio::set_time_scale`, `core::audio::update`, which also steps a mixer snapshot's blend), all through the mixer's command queue;
   once the output plays (in a browser, after the first click, key or touch; `platform::audio_output_unlocked`), `audio_unlock` emits `core::audio_unlocked` (Lua's `"audio_unlocked"`), once;
   the mix itself runs on the audio device's thread, on real time, its voices at the time scale, so a long frame neither glitches the sound nor waits for it,
   and it is silent while the game is suspended (below), its voices at a time scale of 0. With an audio middleware playing in place of the mixer (below), the mixer has no device and the occlusion and reverb zones do not run;
   `audio_middleware` (`runtime::audio_middleware_driver`) then hands the middleware the active listener's pose and every `audio_event_component`'s place and velocity, and runs its update,
   on real time.
7. **`render_extract`** (only for a frame that is drawn) — begin the tools' frame (`runtime::tool::begin_frame`: an editor builds its panels), which may edit nodes too;
   restyle and lay out again each UI document whose classes, states, theme, drawable, scale, safe area or label text changed, then
   extract the frame's meshes, UI elements, lights and cameras, with instance records, joint palettes and UI quads, into the `render_world` (`runtime::extract_render_proxies`),
   so every pose and every piece of per-frame data the renderer reads comes from this one point;
   tell the screen-reader bridges what the UI just laid out shows and apply their readers' actions (`accessibility`, `runtime::accessibility_service::update`);
   stream the cooked textures by how large those meshes are drawn (`rendering_engine::collect_texture_demand`, `asset_cache::update_streaming`);
   finish the tools' frame (`runtime::tool::end_frame`: an editor records its gizmos and the physics wireframe from the proxies just written through the debug-draw functions,
   draws the debug-draw text labels and ends its ImGui frame).
8. **Render** — `renderer::render()`: in tools builds the debug-draw list becomes the debug line proxies, the pass list is validated again if a pass was added or removed since the last frame,
   the mesh and UI proxies become the frame's draw lists, the resource store is cleared and seeded with the renderer's targets, then every enabled pass's `prepare`, then every enabled pass's `record`,
   bracketed by `gpu::device::begin_frame`/`end_frame`;
   the device presents inside `end_frame`.
   The renderer runs on real time (`frame_context::time_seconds`, `delta_seconds`), whatever the time scale.
   Right after it, `runtime::frame_capture` (`runtime/frame_capture.hpp`) writes the frame's statistics line (`--stats-out`) and, on its frame, the screenshot (`--screenshot`),
   when the diagnostics settings ask for them.

While the time scale is 0 the fixed steps do not run, and neither do the physics interpolation, the scene update's hooks or the animation;
everything else does, so the input, the tools, the UI and the deferred commands keep going.

## How to

- **Add a component:** any default- and copy/move-constructible struct works with no registration to exist on a node;
  give it an `on_update(node&)` method for per-frame logic (or `on_fixed_update(node&)` for per-fixed-step logic) and, when it must run before or after the behaviours or another type,
  a `static constexpr int update_order` (`runtime/component.hpp`),
  attach it with `node::add_component<C>(value)`, and register it (`registry.register_component<C>("name")`, `runtime/reflection.hpp`) with its fields:
  what scene files save and load, and what `scene::clone` copies (each field at its C++ type, so a shared mesh or clip stays shared;
  a field with no data form is a `handle`, copied but never saved):
  an engine component in its area's `runtime/components/component_types_<area>.cpp` (a new area's function called at the end of `runtime::register_component_types`, `runtime/components/component_types.cpp`, which keeps the registry's order),
  a game module's in its `REFLECT_TYPES()` block.
  An unregistered type is cloned through its `clone()` or its copy constructor.
- **Draw debug geometry:** call the `rendering_engine::debug_draw` functions (`rendering_engine/debug_draw/debug_draw.hpp`) every frame the geometry should show
  — from a behaviour with `*owner().scene()->world()`, from a tool with `renderer->world()` — or once with a duration;
  they cost nothing outside tools builds.
- **Add a script:** attach `runtime::add_behavior<runtime::lua_behavior>(node, *services.scripts, "scripts/foo.lua")`, or a visual script's `.vscript.json` (assets/visual_script.hpp),
  whose Lua the host generates as it loads it, so it runs, saves and reloads as a Lua script does,
  and whose instance's record of the nodes it ran a tool reads with `lua_behavior::read_visual_script_trace`;
  the script, read through the VFS, returns a table implementing any of `on_start`, `on_enable`, `on_disable`, `on_fixed_update(dt)`, `on_update(dt)`, `on_destroy` (`dt` in seconds of game time),
  and reads the clock through the `time` global (`time.delta`, `time.scale`, `time.paused`, ...).
  A function a usertype offers (a method, or a function of its type table such as `vec3.cross`) is bound through `runtime::scripting::function_member` (`runtime/scripting/lua_state.hpp`),
  which makes the Lua function once, so a lookup allocates nothing and a script cannot replace it through a value.
  A binding added to the API is documented in `runtime/scripting/lua_behavior.hpp` and declared in `runtime/scripting/api.lua`,
  the Lua language server stub editors autocomplete from (the repository's `.luarc.json` points at it);
  `alpha_tests` fails when a global table's entry is missing from the stub, or the stub declares a function the host does not bind.
- **Add a system:** `services().systems->add(runtime::stage::update, "name", [](const runtime::frame_time& time) { ... }, {.order = ..., .while_paused = ...})` (`runtime/scheduler.hpp`) from whatever
  owns the logic, a behaviour say, which keeps the returned `runtime::system_registration`: the system runs once per frame (once per fixed step in a fixed stage) until the registration goes.
  Place it relative to the engine's systems with an order from `runtime::engine_order`; a system that must keep running while the game is paused (a tool, UI) sets `while_paused`.
