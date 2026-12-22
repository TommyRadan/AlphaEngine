// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lua_behavior.hpp
 * @brief A behaviour whose logic is a Lua script.
 *
 * @ref runtime::lua_behavior is an ordinary native @ref runtime::behavior —
 * attached with @ref runtime::add_behavior, driven by the same
 * @ref runtime::behavior_component, saved by the same scene serializer —
 * that forwards each lifecycle hook to a script. The native path stays the
 * source of truth; the script is a thin attach point:
 * @code
 * runtime::add_behavior<runtime::lua_behavior>(prop, *services.scripts, "scripts/bob.lua");
 * @endcode
 *
 * **The script** is a file read through the VFS, or a visual script, a
 * graph of events, flow and data (a @c .vscript.json file,
 * assets/visual_script.hpp) whose Lua the host generates as it loads it
 * and which runs as the rest of this file says. It returns a table — the
 * script's class — with any of the hooks @c on_start, @c on_enable,
 * @c on_disable, @c on_fixed_update(dt), @c on_update(dt) and
 * @c on_destroy, each called with @c self, when and as often as the native
 * hook of the same name (runtime/behavior.hpp; both deltas in seconds of game
 * time, as there). The contact hooks @c on_collision_enter(other, point,
 * normal, impulse), @c on_collision_stay and @c on_collision_exit (the same
 * arguments: the node touched, a world-space contact point, the normal
 * pointing towards @p other and the impulse, in newton-seconds, the two
 * met with at the step's new contact points, 0 for none;
 * @c physics::collision_event::impulse) and @c on_trigger_enter(other) and
 * @c on_trigger_exit(other) (the trigger's node or the node overlapping
 * it) are called on an enabled behaviour after each fixed step whose
 * simulation started, kept or ended a contact of its node's body; the
 * animation hook @c on_animation_state(layer, state, previous) (the names
 * of the graph's layer, the state it entered and the one it left) is
 * called on an enabled behaviour after each fixed step in which the graph
 * of its node's animator took a transition, once the step's animators have
 * all advanced, and @c on_animation_event(name, data, weight, clip) (the
 * event's name and data, @c nil when it has none, how much the playback
 * that crossed it counts in the pose, 0 to 1, and the clip's name) after
 * them, once for each clip event the animator's clips crossed in the step
 * (runtime::animation_clip_event), and @c on_smart_object_use(kind, user,
 * slot, action) (@c "claimed", @c "used" or @c "released", the user's and
 * the slot's nodes, @c nil once gone, and the action claimed for, or @c nil)
 * as a slot of its node's smart object is claimed, used and released
 * (runtime/ai/smart_objects.hpp); a structural change asked for from one of these waits for
 * the scene's next drain, as from an update. It may declare a @c properties table of defaults:
 * @code
 * local bob = {
 *     properties = { height = 0.5, speed = 1.0 },
 * }
 *
 * function bob:on_start()
 *     self.base = self.node.position
 *     self.time = 0
 * end
 *
 * function bob:on_update(dt)
 *     self.time = self.time + dt
 *     self.node.position = self.base + vec3(0, 0, self.height * math.sin(self.time * self.speed))
 * end
 *
 * return bob
 * @endcode
 * Each behaviour gets its own @c self: a table whose fields are its state,
 * that falls back to the class for anything it does not hold (the hooks),
 * that starts with a copy of every property default, and whose @c node is
 * the node the behaviour is attached to. A property default may be a
 * boolean, a number, a string, or a @c vec2, @c vec3, @c vec4 or @c quat;
 * the properties are what a scene file saves of @c self (see
 * @ref lua_behavior::property_fields). A script runs in an environment of
 * its own, so a global it assigns stays private to it; its @c _G is that
 * environment, so it cannot change the globals other scripts see.
 *
 * **Limits.** A script reaches files only through the engine API, which
 * reads through the VFS; it has no io, os, package or debug library and
 * cannot load code. One call into it may run a bounded number of
 * instructions and the Lua state may hold a bounded amount of memory
 * (runtime/scripting/script_host.hpp, @c engine_settings::scripting).
 *
 * **Errors.** An error a hook raises — a Lua error, or a misuse of the API
 * such as touching a destroyed node — is logged with the script file and
 * line and a traceback, and stops that behaviour: its script gets no further
 * calls (until a hot reload, see runtime/scripting/script_host.hpp). A
 * script that does not load (missing, a syntax error, not returning a
 * table) is logged the same way and leaves the behaviour idle. Nothing a
 * script does takes the engine down.
 *
 * **The API** a script sees, besides Lua's base, string, table, math, utf8
 * and coroutine libraries, is listed below; runtime/scripting/api.lua
 * declares the same API as Lua language server annotations, for an
 * editor's autocompletion (a unit test keeps the two in step):
 * - @c vec2, @c vec3, @c vec4 — built as @c vec3(x, y, z) (or
 *   @c vec3.new), @c vec3(s), @c vec3() or @c vec4(xyz, w); fields @c x,
 *   @c y, @c z, @c w; @c + @c - @c * @c / (by a vector or a number),
 *   unary @c -, @c ==, @c tostring; @c dot, @c length, @c normalize,
 *   @c distance, @c lerp (and @c cross for @c vec3), callable as
 *   @c a:dot(b) or @c vec3.dot(a, b); @c vec3.world_up(),
 *   @c world_forward(), @c world_right(). A @c vec3 holds doubles, so
 *   a position far from the origin keeps its place in a script; @c vec2
 *   and @c vec4 hold floats. Values, not references:
 *   @c node.position.x = 1 changes a copy, @c node.position = p moves the
 *   node.
 * - @c quat — @c quat() (identity), @c quat(w, x, y, z); fields @c w @c x
 *   @c y @c z; @c q * q, @c q * vec3 (rotates it), @c q * s, @c + @c -,
 *   unary @c -, @c ==; @c quat.from_euler(v), @c quat.look_at(dir[, up]),
 *   @c quat.from_basis(x, y, z), @c quat.slerp(a, b, t), @c quat.nlerp;
 *   @c q:euler(), @c q:normalize(), @c q:inverse(), @c q:dot(o),
 *   @c q:to_mat4().
 * - @c mat4 — @c mat4() (identity) or @c mat4(d); @c m:get(col, row) and
 *   @c m:set(col, row, v), 1-based; @c m * m, @c m * vec4, @c vec4 * m,
 *   @c ==; @c mat4.translate, @c rotate, @c scale (each also applied to a
 *   matrix given first), @c look_at, @c perspective, @c ortho;
 *   @c m:inverse(), @c m:transpose().
 * - a node (@c self.node, or any node a script reaches) — @c name,
 *   @c active, @c position, @c rotation (a @c quat), @c euler (radians),
 *   @c scale — local, readable and assignable; @c world_position
 *   (assignable), @c world_matrix, @c forward, @c right, @c up (in the
 *   parent's frame), @c active_in_hierarchy, @c destroy_pending (read
 *   only); @c look_at(target[, up]); @c parent (assignable, @c nil for the
 *   scene root), @c children(), @c find(name), @c scene();
 *   the component accessors (@c nil when the node has none):
 *   - @c audio_event()
 *   - @c audio_source()
 *   - @c buoyancy()
 *   - @c camera()
 *   - @c character_controller()
 *   - @c decal()
 *   - @c destructible()
 *   - @c fluid()
 *   - @c foliage()
 *   - @c joint()
 *   - @c light()
 *   - @c particles()
 *   - @c pawn()
 *   - @c ragdoll()
 *   - @c rigidbody()
 *   - @c soft_body()
 *   - @c spawn_point()
 *   - @c terrain()
 *   - @c volume()
 *   - @c water()
 *
 *   @c script([path]) (the @c self of the node's first scripted behaviour, or of the first running the script at
 *   @p path; @c nil when there is none), @c scripts() (every scripted behaviour's @c self, in the order they were
 *   added),
 *   @c add_script(path[, properties]) (attaches the script at the VFS path
 *   @p path after the node's other behaviours, with the declared properties
 *   @p properties names set before it starts, and returns its @c self; a
 *   script that does not load, an undeclared property and a value of
 *   another kind are errors); @c valid(). Changing @c active or @c parent from a hook is
 *   applied once the stage that ran the hook finishes (after the fixed
 *   step, or after the update), as the native deferred commands are.
 * - a scene (@c node:scene()) — @c root, @c create_node([name[, parent]]),
 *   @c destroy_node(node) (deferred, like @c scene::destroy_node),
 *   @c find(name), @c valid(); @c name (the name the scene manager loaded
 *   it under), @c source (the VFS path of the file it was loaded from, or
 *   @c nil) and @c enabled (assignable: a disabled scene draws and updates
 *   nothing, see @c scene_manager::set_enabled), and
 *   @c bake_lighting([options]), which bakes its lightmaps and irradiance
 *   volumes on the GPU (@c runtime::bake_lighting; @c directory, @c name,
 *   @c resolution, @c texels_per_unit, @c samples, @c samples_per_pass,
 *   @c bounces, @c seed, each count bounded) and returns the lightmaps
 *   written, then the volumes, or @c nil and the reason; it blocks the frame until it is done, logging its
 *   progress, and the next frame's delta is clamped to the clock's
 *   @c max_delta_time.
 * - @c scenes — @c load(path_or_guid[, { additive = true }]) loads a scene
 *   file, named by its VFS path or its GUID, once the frame's update is
 *   done (a load replaces scenes, which may be mid-walk when it is asked
 *   for): a single load (the default) unloads every scene but the
 *   persistent one, an additive one keeps them; the file must exist when
 *   it is asked for, and once loaded the engine emits @c "scene_loaded"
 *   (@c name, @c reference, @c additive, @c scene).
 *   @c load_async(path_or_guid[, { additive = true }]) loads one without
 *   blocking a frame (@c runtime::scene_manager::load_async: the file and
 *   the asset files it names read on the I/O thread, parsed on the job
 *   pool, instantiated once all are read) and returns a @c scene_loading
 *   to poll for a loading screen: @c progress (0 to 1), @c files_read,
 *   @c files_total, @c done, @c failed, @c error (the file at fault),
 *   @c name and @c scene (@c nil until loaded). @c unload(scene_or_name)
 *   (false when it is not loaded, or is the persistent scene; deferred from
 *   a hook), @c active(), @c set_active(scene), @c persistent(),
 *   @c find(name) (@c nil when none is loaded) and @c loaded() (every
 *   loaded scene, the persistent one first).
 * - @c audio — the mixer's buses (core/audio/audio.hpp), in a build with
 *   audio: @c unlocked() (whether the output plays; in a browser, false
 *   until the first click, key or touch, then @c "audio_unlocked"),
 *   @c bus(name) (@c nil for none) and @c add_bus(name, [parent]) give
 *   an @c audio_bus (@c name, @c parent, @c volume, @c muted, read-only
 *   @c level and @c duck_gain, and @c add_effect{type, ...}, which appends
 *   an @c audio_effect to the bus's chain, and @c effects()); an
 *   @c audio_effect (an EQ band, a low- or high-pass, a compressor, a
 *   limiter, a delay, a reverb or a convolution reverb, whose
 *   @c response and @c second_response name impulse responses by path,
 *   core/audio/audio_effects.hpp) reads and
 *   sets each of its parameters by name, so a script animates it frame by
 *   frame, and @c remove() takes it off; @c duck{target, trigger, amount_db,
 *   threshold_db, attack, release} adds a ducking rule and returns its id,
 *   @c remove_duck(id) removes it; @c define_snapshot(name, buses) keeps a
 *   snapshot (each bus by name with a volume, or a table of @c volume and
 *   @c muted), @c apply_snapshot(name, [seconds]) blends to it and
 *   @c blending() tells whether a blend runs; @c spatialization() names how
 *   the mix places a spatial voice (@c "panning" or @c "hrtf", the head
 *   model, core/audio/audio_hrtf.hpp), @c set_spatialization(name) changes
 *   it (an unknown name is an error), crossfading each voice into the new
 *   placement, and @c binaural_voices() counts the voices the last mixed
 *   block placed through the head model; @c speakers() names the speakers
 *   the mix plays to (@c "stereo", @c "headphones", @c "quad", @c "5.1" or
 *   @c "7.1", core/audio/audio_speakers.hpp), @c channels() counts its
 *   channels and @c output_channels() the device's; @c define_concurrency(name,
 *   max_voices, [rule]) defines a concurrency group (@c "oldest",
 *   @c "quietest", @c "farthest", @c "lowest_priority" or @c "refuse"),
 *   @c voice_counts() gives the voices playing as @c {real, virtual}, and
 *   @c max_voices() and @c set_max_voices(n) read and set how many the mix
 *   plays at once (the rest virtual); @c play_sound(path, [options]) plays a
 *   sound container (assets/sound_container.hpp, runtime/sound_player.hpp)
 *   and gives a @c sound_instance (@c stop(), @c playing, @c voices,
 *   @c set_parameter, @c parameter, @c set_switch, @c set_position,
 *   @c set_gain), @c play_graph(path, [options]) plays an audio graph
 *   (assets/audio_graph.hpp) and gives a @c graph_voice (@c stop(),
 *   @c playing, @c set_parameter(name, value), @c trigger(name),
 *   @c set_position, @c set_gain), either option table's @c unscaled
 *   playing it at real time whatever the game's time scale, and
 *   @c set_switch(name, value) and
 *   @c switch(name) set and read a switch's global value; @c save_settings() writes the
 *   built-in buses' volumes and the spatialization to the user's settings
 *   file for the next start; @c middleware() names the audio middleware
 *   playing in place of the mixer (runtime/audio_middleware.hpp; @c nil for
 *   none), @c load_bank(path) and @c unload_bank(path) load and unload one
 *   of its banks by VFS path, and @c set_parameter(name, value) sets one of
 *   its global parameters.
 * - @c saves — save games (runtime/save_game.hpp): @c save(slot) captures
 *   the loaded levels now and writes them to the slot in the background,
 *   @c load(slot) reads the slot in the background and loads it between
 *   frames (both return false for a slot name that is not 1 to 64 ASCII
 *   letters, digits, @c '_' or @c '-', which is an error); @c exists(slot),
 *   @c remove(slot), @c list() (the slots holding a save), @c busy();
 *   @c game_version() and @c set_game_version(v), the game's data version a
 *   save is written with. Each save and load ends in an engine event,
 *   @c "save_written" or @c "save_loaded" (@c slot, @c ok and, on a
 *   failure, @c error). A script takes part through two hooks of its own:
 *   @c on_save(self), called as a save is made on a node a @c "save"
 *   component marks, returns the script's state (@c nil, booleans,
 *   numbers, strings, the math values and tables of them, keyed by
 *   strings, numbers or booleans); a hook that fails, or returns anything
 *   else, fails the save. After a load, the script's saved properties and
 *   then @c on_load(self, state, game_version) are handed back right after
 *   the script's @c on_start, with the game version the save was made with,
 *   so the script migrates the state of an older version itself.
 * - @c prefab — @c instantiate(path_or_guid[, parent]) builds the prefab
 *   file under @p parent (by default the root of the calling script's
 *   scene, or of the active scene outside a hook) as a linked instance and
 *   returns its root node at once; from a hook the new nodes join the
 *   hierarchy, and a disabled one is disabled, at the scene's next drain,
 *   and their scripts start on the next update. A missing file is an
 *   error.
 * - @c assets — @c texture(path_or_guid[, { linear = true }]),
 *   @c font(path_or_guid), @c audio(path_or_guid) and @c mesh(reference)
 *   (a procedural shape's key or @c "gltf:<model file>#mesh<i>/prim<j>")
 *   return an asset handle, checked to exist (and, for a file the asset
 *   database knows, to be of that kind); @c guid_of(path) and
 *   @c path_of(guid) (@c nil when the database does not know it);
 *   @c set_fallback_fonts(fonts) has every font fall back to @p fonts
 *   (paths, GUIDs or font handles), in order, for a codepoint it has no
 *   glyph for, in text laid out from then on (the Japanese and Arabic of a
 *   Latin font's labels; @c asset_cache::set_fallback_fonts). A handle
 *   has @c kind, @c path (what a field takes), @c guid (@c nil when the
 *   database does not know the file) and @c loaded; it keeps its asset
 *   loaded while it lives (a mesh, texture or font loads only in an engine
 *   that renders), and a component field naming an asset of its kind, or a
 *   label's @c font, takes it in place of a path. @c model(path_or_guid)
 *   starts loading a glTF model (a @c .gltf or @c .glb under the content
 *   root, or a native path) in the background and returns its handle;
 *   @c node:add_model(model[, on_spawned]), from a hook, spawns it under
 *   the node once it has loaded (rotated from glTF's +Y up to the
 *   engine's +Z up) and then calls @c on_spawned(min, max) with the box
 *   around it as placed under a parent at the origin (no arguments for a
 *   model with nothing to bound); the node keeps the model loaded for as
 *   long as it lives, and the pending spawn and its callback belong to the
 *   behaviour whose hook asked for them.
 * - @c materials — @c create(template) makes a new instance of the
 *   registered material template named @p template (the built-in
 *   @c "standard", @c "phong", @c "basic", ..., the @c "eye" and
 *   @c "eye_occlusion" templates, which it registers the first time, or one
 *   a game registered),
 *   owned by the script and whatever mesh draws with it;
 *   @c from_graph(graph) one of the template of the material graph
 *   @p graph names (its path under @c shaders/, @c "shaders/<path>.matgraph.json",
 *   or its GUID), registering the template the first time
 *   (runtime::register_material_graph; a graph that does not register is
 *   an error); @c templates() lists the names. A material handle has @c template;
 *   @c set(name, value) (a parameter the template declares, or a built-in
 *   template's own setting — a standard material's @c base_color,
 *   @c metalness, @c roughness, @c emissive, @c emissive_intensity,
 *   @c occlusion_strength, @c ibl_intensity, @c alpha_cutoff, @c ior,
 *   @c specular_factor, @c specular_color (a linear @c vec3),
 *   @c clearcoat_factor, @c clearcoat_roughness, @c sheen_color (a linear
 *   @c vec3), @c sheen_roughness, @c anisotropy_strength,
 *   @c anisotropy_rotation (in radians), @c subsurface_color (a @c vec3),
 *   @c subsurface_radius, @c transmission_factor, @c thickness,
 *   @c attenuation_distance, @c attenuation_color (a linear @c vec3),
 *   @c diffuse_transmission_factor, @c diffuse_transmission_color (a linear
 *   @c vec3); a phong material's
 *   @c diffuse, @c specular, @c shininess; a basic material's
 *   @c color; an eye's look (rendering_engine::eye_look_setting_names:
 *   @c pupil_size, @c iris_color, a linear @c vec3, @c sclera_color,
 *   @c iris_radius, @c iris_depth, @c ior, ...) — as a number, a vector, or a colour as a @c vec3 or @c vec4;
 *   a name the template has not, or a value of another kind, is an error),
 *   @c get(name) (a declared parameter, or an eye's look setting, as a
 *   @c vec4, or @c nil),
 *   @c set_texture(slot, texture) (a declared slot, or a standard
 *   material's @c albedo_map, @c normal_map, ... maps, given a texture
 *   asset, a render texture or a path) and @c clear_texture(slot), @c set_keyword(name,
 *   enabled) and @c has_keyword(name); and the render state @c opacity,
 *   @c blending, @c transparent, @c double_sided, @c wireframe,
 *   @c depth_test, @c depth_write, @c fog, @c order_independent and
 *   @c translucent_shadow,
 *   readable and assignable, and
 *   @c reactive, how far a temporal upscaler (FSR 2) trusts the current
 *   frame over its history where the surface is drawn, from 0 to 1.
 *   @c node:add_component("mesh", { mesh = ..., material = m }) draws the
 *   mesh with the instance @p m; @c node:material() is the instance the
 *   node's mesh draws with when the mesh shares its ownership (a material a
 *   script or a scene file gave it; one a scene file describes may be
 *   shared with the meshes built from the same description), or @c nil.
 *   A @c "line" or @c "instanced" material also takes @c color, and a @c "points" material
 *   @c color, @c size (pixels) and @c size_attenuation (a boolean).
 *   Materials need a running engine (a renderer).
 * - lines and points — @c node:add_lines(props) gives the node a line,
 *   drawn at its pose: @c positions (a list of @c vec3, two or more),
 *   @c colors (a @c vec3 per position, optional), @c mode (@c "strip", the
 *   default, or @c "segments", a line per pair) and @c material (from
 *   @c materials.create("line")); @c node:add_points(props) a point cloud
 *   from @c positions, @c colors and a @c "points" @c material; and
 *   @c node:add_instances(props) draws @c count copies of @c mesh (a mesh
 *   asset) in one instanced draw with an @c "instanced" @c material (unlit)
 *   or a @c "standard" one set to @c instanced (lit and shadowed, each
 *   instance's colour tinting the base colour), and
 *   returns an @c instances handle (@c node:instances() returns it again,
 *   or @c nil for a node that draws none): @c count, @c set_transform(i, m)
 *   (a @c mat4 in world space; the node's pose does not move the instances)
 *   and @c set_color(i, c) (a @c vec3 or @c vec4), for @c i from 1 to
 *   @c count, and their batched forms, which write many instances in one
 *   call: @c set_transforms(list[, first]) (16 numbers per instance, each
 *   @c mat4 column by column, or a @c mat4 each) and
 *   @c set_colors(list[, first]) (4 numbers per instance, or a @c vec3 or
 *   @c vec4 each), from instance @c first (1 by default) on; a list that
 *   runs past @c count, or holds anything else, is an error. The node
 *   keeps the material alive while it draws; one renderable per node, and
 *   each needs a node of a running engine's scene.
 * - components by type — @c node:add_component(type[, fields]) adds a
 *   component of the type registered under the name @p type (the name a
 *   scene file uses: @c "light", @c "camera", @c "decal", @c "particles", @c "mesh",
 *   @c "rigidbody",
 *   @c "collider", @c "character_controller", @c "joint", @c "vehicle",
 *   @c "audio_source", @c "audio_reverb_zone", @c "audio_event", ... and
 *   any a game module
 *   registers), with the registered fields @p fields names set before it
 *   attaches, and returns a handle to it (an error when the node already
 *   has one); @c get_component(type) (@c nil when it has none),
 *   @c has_component(type), @c remove_component(type) (deferred from a
 *   hook, like @c scene::defer_remove_component; false when it had none)
 *   and @c components() (the registered names of the node's components).
 *   A handle reads and writes the type's registered fields by name, each
 *   as its kind: numbers, booleans, strings (also for an asset reference),
 *   the math types (a colour is a @c vec3 or @c vec4), an enumeration by
 *   its value's name, an object (a material) as a table naming its type
 *   under @c type, e.g.
 *   @c { type = "standard", base_color = vec4(1, 0, 0, 1) }, or
 *   @c { type = "graph", graph = "shaders/<path>.matgraph.json", tint = vec4(1, 0, 0, 1) },
 *   whose fields beyond its type's own are the graph's declarations
 *   (runtime::graph_material_description); a field
 *   that applies only before attaching (a light's @c kind, a mesh's
 *   @c mesh) can only be given to @c add_component. It also has
 *   @c type, @c node and @c valid(), and, for a mesh,
 *   @c morph_target_count(), @c morph_target(name) (the 1-based index of
 *   the first target of that name, or @c nil), @c morph_weight(target)
 *   and @c set_morph_weight(target, weight), a target named by its
 *   1-based index or its name (an error for one the mesh lacks); for an
 *   animator, @c set_graph(reference) (plays the animation graph asset,
 *   a @c .animgraph.json file named by its path or its GUID, over the
 *   animator's skeleton and clips, @c nil goes back to the clips; an error
 *   when it cannot be read or played),
 *   @c set_rig(reference) (runs the rig graph asset, a @c .rig.json file
 *   named by its path or GUID, over the graph's pose, @c nil takes it off;
 *   runtime/animation/rig_graph.hpp), @c set_rig_input(name, value) (a
 *   number for a scalar input, a @c vec3 for a vector input or a point
 *   input's world position),
 *   @c set_face(reference) (gives the animator the expressions of a face
 *   asset, a @c .face.json file named by its path or GUID, over the model's
 *   face rig, assets/face_rig.hpp; @c nil takes it away),
 *   @c set_expression(name, weight, seconds) (eases an expression of the
 *   face; an error without a face or for one it lacks), @c expression(name)
 *   and @c face_shape(name) (a shape's weight, by ARKit's name, from the
 *   expressions and the lip sync), @c play_line(path) (moves the mouth with
 *   a viseme track, a @c .visemes.json file, on the animator's own clock;
 *   a dialogue line said from its node does so by itself),
 *   @c stop_line(), @c speaking() and @c viseme(name) (a viseme's weight),
 *   @c has_graph(), @c set_float(name, v), @c set_int(name, v),
 *   @c set_bool(name, v), @c set_trigger(name), @c reset_trigger(name),
 *   @c parameter(name) (a boolean for a bool or trigger, else a number),
 *   @c state(layer), @c set_state(name, layer, fade, blend) (@c blend
 *   @c "cross_fade", the default, or @c "inertialize"),
 *   @c inertialize(duration) (decays the pose from what showed to what the
 *   graph plays over @c duration seconds; graph_instance::inertialize),
 *   @c set_desired_velocity(v, facing) (asks the graph's motion matching to
 *   move at the world-space @c vec3 velocity, facing @c facing or the way it
 *   moves; @c nil stops asking; animator_component::set_desired_velocity),
 *   @c set_trajectory(points) (a list of @c { time, position, facing }
 *   world places and facings for it to follow instead; @c nil or an empty
 *   list clears it),
 *   @c layer_weight(layer), @c set_layer_weight(layer, w),
 *   @c set_root_motion(target, mode) (hands the graph's root motion to the
 *   node @p target each fixed step, moving its transform, @c "transform",
 *   the default, or walking its character controller,
 *   @c "character_controller"; @c nil stops) and @c root_motion() (the
 *   latest step's movement and turn in the target's frame, a @c vec3 and a
 *   @c quat), @c set_ik_target(name, target, weight, rotation) (aims the
 *   graph's IK solver at a world-space @c vec3 or a node, @c nil turning
 *   it off; a full-body effector also turns its joint to the world-space
 *   @c quat @c rotation when given),
 *   @c retarget(model, options) (adds the clips of another model, an
 *   @c assets.model handle, retargeted onto the animator's skeleton
 *   through both models' humanoid rigs, runtime/animation/retarget.hpp;
 *   @c false while the model loads, an error when it failed to or either
 *   rig lacks a bone retargeting needs; @c options.plant_feet, @c true by
 *   default, turns the legs so the feet go where the model's go),
 *   @c clip_names() (the names of the animator's clips),
 *   @c set_update_lod(on) (@c true updates the animator less often with
 *   distance and while unseen, @c false every fixed step, @c nil follows
 *   the engine's @c animation.update_lod setting; runtime/animation/update_lod.hpp),
 *   @c update_lod() (that override, or @c nil), @c update_interval()
 *   (every how many fixed steps it advances) and @c update_count() (how
 *   many times it has advanced), a layer
 *   named by its 1-based index or its name, the first when @c nil (an
 *   error for a parameter or layer the graph lacks, or with no graph
 *   set); for a rigidbody,
 *   @c add_force(f), @c add_force_at(f, p), @c add_torque(t),
 *   @c add_impulse(i), @c add_impulse_at(i, p), @c add_angular_impulse(i),
 *   @c wake_up() and @c is_sleeping(); for a character controller,
 *   @c move(v), @c jump(speed), @c set_velocity(v), @c velocity() and
 *   @c is_grounded(); for a joint, @c position() and
 *   @c is_simulated(); for a vehicle, @c set_input(throttle, steering,
 *   brake, handbrake) (the brake and handbrake 0 when left out),
 *   @c set_throttle(v), @c set_steering(v), @c set_brake(v),
 *   @c set_handbrake(v), @c set_gear(n), @c input() (a table of the five),
 *   @c is_simulated(), @c forward_speed(), @c engine_rpm(), @c gear(),
 *   @c wheel_count(), @c wheels_in_contact() and @c wheel(i) (wheel @p i,
 *   1-based, as a table: @c contact, @c contact_point and @c contact_node
 *   while it touches the ground, @c suspension_length, @c steer_angle,
 *   @c rotation and @c spin; an error past the last wheel), its settings
 *   being its fields (@c max_engine_torque, @c axle_1, ...); for a
 *   navigation agent (@c "nav_agent"),
 *   @c set_destination(v), @c stop(), @c destination() (@c nil without
 *   one), @c arrived(), @c velocity(), @c on_mesh(), @c on_unloaded_ground()
 *   (waiting on a streamed world's cell that is not loaded), @c set_filter(f) (a
 *   navigation filter, below; @c nil for the default), @c filter(),
 *   @c set_flying(on) and @c flying() (whether it flies through a navigation
 *   volume); for a behaviour
 *   tree (@c "behavior_tree"), @c blackboard() (its blackboard: @c get(key),
 *   @c set(key, value) — @c nil erases — @c has(key), @c clear([key]) and
 *   @c keys(), each value nil, a boolean, a number, a string, a @c vec3 or
 *   a node; an error once the tree is replaced or gone), @c status() (what
 *   the root answered last: @c "idle", @c "running", @c "success" or
 *   @c "failure"), @c active_path() (the running nodes' names, the root
 *   first), @c scores() (the last score a utility selector gave each of
 *   its named children, by name, runtime/ai/utility.hpp) and @c halt(); for a state tree (@c "state_tree"),
 *   @c blackboard() (as a behaviour tree's), @c state() (the active leaf
 *   state's name, or @c nil when none is), @c in_state(name) (whether the
 *   state named @p name is on the active path), @c state_time() (seconds
 *   in the active leaf state), @c active_path() (the active states' names,
 *   the root first), @c send_event(name) (seen by the next tick's
 *   transitions) and @c stop(); for perception (@c "perception", with the
 *   engine's physics), @c target() (the nearest node it sees, or @c nil),
 *   @c sees(node), @c visible() (the nodes it sees), @c last_seen() and
 *   @c heard() (where it last saw the target it saw last and heard a
 *   noise it remembers, or @c nil), @c heard_source() (what made that
 *   noise, or @c nil) and @c forget(); a behaviour tree's leaves written in Lua are
 *   runtime/scripting/script_leaf.hpp's; for a pawn (@c "pawn"), the input
 *   its player controller writes each fixed step, or a script writes:
 *   @c move() and @c look() (a @c vec2), @c set_move(v) and @c set_look(v)
 *   (a @c vec2, or @c x, @c y), @c action_down(name),
 *   @c action_pressed(name), @c action_released(name),
 *   @c set_action(name, down[, pressed[, released]]) and @c player() (the
 *   player possessing it, or @c nil); for an audio
 *   source, @c play(),
 *   @c stop() and @c is_playing(); for an audio event (@c "audio_event"),
 *   @c play(), @c stop(), @c is_playing() and @c set_parameter(name, value);
 *   for a sequence player
 *   (@c "sequence_player"), @c play() (from where it is, from the start
 *   once it has finished), @c pause(), @c stop() (back to the start, the
 *   cameras it cut to put back), @c seek(time) (posing the sequence there
 *   at once; the events before it do not fire), @c time(), @c length() and
 *   @c is_playing(); for a GPU-animated crowd (@c "animated_instances"),
 *   instances numbered from 1: @c add(position[, clip[, speed[, time[,
 *   loop[, yaw]]]]]) (a clip by name or number; the new instance's number,
 *   @c nil for a clip the texture lacks), @c velocity(clip) (the travel a
 *   second a clip baked in place carries a copy, in the node's space, a
 *   @c vec3), @c set_placement(i, position[, yaw[,
 *   scale]]) (@c yaw in degrees about +Z; one left out keeps the
 *   instance's own), @c position(i), @c play(i, clip[,
 *   fade[, time[, loop]]]), @c set_speed(i, speed), @c speed(i),
 *   @c time(i), @c clip(i) (its name), @c count(), @c clear(),
 *   @c is_handed(i) and @c character(i) (the node of the full character
 *   drawing it, or @c nil); a sequence's event keys emit their events to
 *   @c events.on's listeners, with a table of @c sequence (the player's
 *   node) and @c time as the payload; for a particle effect
 *   (@c "particles", also reached as @c node:particles()), @c play(),
 *   @c stop(), @c clear(), @c is_playing(), @c is_alive() (still spawning,
 *   or a particle it spawned may still live), @c set_parameter(name, value)
 *   (a number, a @c vec3 or a @c vec4 as the effect declares the parameter;
 *   an error for a name it lacks or a value of another kind),
 *   @c parameter(name) (@c nil for a name it lacks) and
 *   @c reset_parameters(). A value of the wrong kind, a field the
 *   type does not have and a field that does not apply to the component
 *   (a directional light's @c range) are errors.
 * - typed component handles — a light: @c kind, @c color, @c intensity,
 *   @c cast_shadow, @c range, @c inner_angle, @c outer_angle, and for the
 *   area lights @c width and @c height (rect), @c radius (disc, tube),
 *   @c length (tube) and @c two_sided (rect, disc) and @c ies_profile
 *   (point, spot: the path of its IES profile, which assigning loads and
 *   "" clears), @c light_function (spot, point, directional: the path of
 *   its light function graph) and @c light_function_size (directional)
 *   (where the kind has them); a camera: @c priority, @c main, @c enabled,
 *   @c viewport (a @c vec4: x, y, width and height as fractions of its
 *   target), @c target (a render texture, or @c nil for the window), and
 *   for a perspective camera @c field_of_view (vertical, in radians),
 *   @c near_clip, @c far_clip, @c infinite_far; a decal
 *   (@c node:decal()): @c size, @c color, @c albedo_strength,
 *   @c normal_strength, @c surface_strength, @c roughness, @c metalness, @c sort_order,
 *   @c angle_fade_start and @c angle_fade_end (degrees),
 *   @c fade_distance_start, @c fade_distance_end, @c enabled, and
 *   @c albedo_map, @c normal_map and @c surface_map (the paths they were
 *   loaded from; assigning one loads it through the scene's asset cache,
 *   an error when it does not load, and @c "" clears it); a fluid
 *   (@c node:fluid()): @c play(), @c pause() and @c reset(), @c playing,
 *   @c steps (read only), @c enabled, @c density_scale, @c albedo,
 *   @c emission_strength, @c buoyancy, @c vorticity, @c cooling, and
 *   @c source_rates(index) and @c set_source_rates(index, density_rate,
 *   temperature_rate) of a source numbered 1 to 4; strand hair
 *   (@c node:hair()): @c play(), @c pause() and @c reset(), @c playing,
 *   @c steps, @c strands and @c guides (read only), @c enabled, @c wind,
 *   @c gravity, @c damping, @c root_stiffness, @c tip_stiffness, @c color
 *   and @c roughness; a volume
 *   (@c node:volume()): @c volume (the path of its @c .nvdb file;
 *   assigning one loads it, an error when it does not load, and @c ""
 *   clears it), @c density_scale, @c albedo, @c emission_strength,
 *   @c temperature_scale, @c temperature_offset and @c enabled; a terrain
 *   (@c node:terrain()): @c size, @c height_scale, @c lod_distance,
 *   @c casts_shadow, @c heightmap and @c splat_map (the GUIDs or paths
 *   they were read from; assigning one reads it, an error when it does not
 *   read, and @c "" clears it), @c resolution, @c has_holes and
 *   @c tile_count (read only), @c height_at(x, y) (the surface's height in
 *   the world under the world point, @c nil off the terrain or in a hole)
 *   and @c normal_at(x, y); a foliage layer (@c node:foliage()): @c layer
 *   and @c instances (the GUIDs or paths of its description and its plants;
 *   assigning one reads it, an error when it does not read, and @c ""
 *   clears it, the plants then scattered by the description's rules),
 *   @c instance_count (read only), @c wind_direction, @c wind_strength,
 *   @c wind_frequency, @c scatter(), @c stats(), @c paint(x, y, radius,
 *   type) and @c erase(x, y, radius[, type]) (a brush over a disc of the
 *   node's space, returning the plants placed or removed) and @c save()
 *   (writes the plants to their @c instances file); a water surface
 *   (@c node:water()): @c body (@c "lake" or @c "ocean"), @c size,
 *   @c cell_size, @c color, @c roughness, @c wave(i) and @c set_wave(i,
 *   direction, wavelength, amplitude, steepness) (the 1-based wave, its
 *   direction in degrees), @c height_at(x, y) (the surface's height in the
 *   world over the world point at the simulation's clock, @c nil off a
 *   lake) and @c normal_at(x, y); a reflection
 *   probe (@c node:reflection_probe()): @c size, @c blend_distance,
 *   @c intensity, @c priority, @c baked_capture (the path of the
 *   @c .probe.ktx2 it takes in place of capturing; assigning one loads it,
 *   an error when it does not load, and @c "" clears it), @c capture() and
 *   @c save_capture(path) (writes the current capture: true, or false and
 *   the reason); an irradiance volume (@c node:irradiance_volume()):
 *   @c size and @c spacing (the box and the probes' spacing the next bake
 *   uses) and @c baked (the path of the @c .irradiance.ktx2 it lights with;
 *   assigning one loads it, an error when it does not load, and @c ""
 *   clears it) and @c dynamic (whether the renderer updates its probes as
 *   the scene changes); a rigidbody: @c mass, @c linear_velocity,
 *   @c angular_velocity, @c sleeping, @c add_force(f),
 *   @c add_force_at(f, p), @c add_torque(t),
 *   @c add_impulse(i), @c add_impulse_at(i, p), @c add_angular_impulse(i),
 *   @c wake_up(); a character controller: @c radius, @c height,
 *   @c max_slope_angle (degrees), @c step_height, @c gravity_scale,
 *   @c move_velocity (the velocity it walks at; assigning it walks),
 *   @c velocity (the velocity it moved at over the last step; assigning
 *   it sets it outright for the next step), @c grounded, @c ground_state (@c "on_ground",
 *   @c "on_steep_ground", @c "not_supported" or @c "in_air"),
 *   @c ground_normal, @c ground_velocity, @c ground_node (@c nil in the
 *   air), @c move(v), @c jump(speed) (at the next step, when on walkable
 *   ground); a joint: @c type (@c "fixed", @c "hinge", @c "slider",
 *   @c "distance", @c "cone" or @c "six_dof"), @c connected (the node it
 *   is tied to directly, @c nil when none; assigning @c nil ties it to the
 *   world), @c connected_name (the name of the node it ties to, the
 *   nearest above it; @c "" for the world), @c anchor, @c axis,
 *   @c normal, @c auto_connected_anchor, @c connected_anchor,
 *   @c collide_connected, @c limits_enabled, @c limit_min, @c limit_max
 *   (a hinge's degrees, a slider's metres), @c min_distance,
 *   @c max_distance, @c cone_angle_y, @c cone_angle_z, @c twist_min,
 *   @c twist_max (degrees), @c motor (@c "off", @c "velocity" or
 *   @c "position"), @c motor_target, @c motor_target_rotation,
 *   @c motor_target_angular_velocity (degrees per second),
 *   @c motor_target_position, @c motor_target_velocity,
 *   @c motor_max_force, @c motor_max_torque, @c simulated, @c position (a
 *   hinge's angle, a slider's position, a distance joint's length),
 *   @c rotation (read only), @c set_limits(min, max),
 *   @c set_motor(mode[, target]); a ragdoll: @c mode (@c "kinematic",
 *   @c "simulated" or @c "powered"; assigning switches with no blend),
 *   @c pinned, @c motor_frequency, @c motor_damping, @c motor_max_torque,
 *   @c layer, and the read-only @c simulated, @c sleeping, @c speed and
 *   @c blend (how much it poses the model: 1 limp or powered, falling to
 *   0 as it blends back), @c set_mode(mode[, blend_seconds]) (back to
 *   kinematic, blending to the animation over @p blend_seconds),
 *   @c recover([blend_seconds]) (stands the model up where it lies and
 *   blends back; false when it cannot), @c add_impulse(i[, point]),
 *   @c set_velocity(v), @c part_position(joint) (@c nil without a part
 *   there or bodies), @c set_profile(name[, blend_seconds]) (plays the
 *   asset's profile, @c "" none; false for a name it lacks), the read-only
 *   @c profile, @c hit(point, impulse[, {drop, spread, recovery}]) (pushes
 *   the part nearest @p point and weakens it and its neighbours, which
 *   recover over @c recovery seconds), @c part_strength(joint) and
 *   @c part_offset(joint) (@c nil without a profile, a part or bodies),
 *   @c balance (whether it keeps its balance while playing a profile) and
 *   the read-only @c balance_state (@c "standing", @c "fallen" or
 *   @c "getting_up"); a destructible: @c break_impulse, @c density,
 *   @c debris_lifetime, @c burst_speed, the read-only @c broken and
 *   @c pieces, @c break_at(point[, impulse]) (breaks it at the next fixed
 *   step; false when it is broken or has no fracture) and @c restore();
 *   a soft body: @c pin (@c "none", @c "min_x",
 *   @c "max_x", @c "min_y", @c "max_y", @c "min_z" or @c "max_z"),
 *   @c wind, @c wind_share (how much of the scene's wind blows on it
 *   besides), @c wind_drag, @c wind_turbulence, @c pressure,
 *   @c gravity_factor, @c linear_damping, @c skin_joint,
 *   @c skin_max_distance, the read-only @c skinned, @c simulated,
 *   @c sleeping and @c particle_count, @c add_velocity(v), @c wake(),
 *   @c rebuild() and @c particle_position(i) (from 1; @c nil out of range
 *   or before it is simulated);
 *   an audio source: @c play(), @c stop(),
 *   @c playing, @c gain, @c pitch, @c priority (0 to 255),
 *   @c concurrency (the group it plays in, by name), the read-only
 *   @c virtual, @c sound (the sound container it plays in place of its
 *   clip, by path), @c set_parameter(name, value), @c parameter(name) and
 *   @c set_switch(name, value) (its sound's blend parameters and switches),
 *   @c graph (the audio graph it plays in place of its clip and sound, by
 *   path; its parameters through @c set_parameter) and @c trigger(name),
 *   @c wind_gain (how much of the gain comes and goes with the wind's
 *   level, 0 to 1) and @c wind_parameter (the parameter of its sound or
 *   graph the level drives), @c bus (the mixer bus it plays into,
 *   by name), @c min_distance, @c max_distance, @c rolloff, @c curve
 *   (@c "linear", @c "inverse", @c "exponential" or @c "custom") and
 *   @c curve_points (a custom curve's, at most eight @c vec2s of a
 *   distance and a gain); @c occlusion, @c occlusion_gain_db,
 *   @c occlusion_cutoff, @c occlusion_radius, @c occlusion_layers,
 *   @c occlusion_time and the read-only @c occlusion_amount (0 open to 1,
 *   from the physics rays); @c doppler, @c cone_inner_angle,
 *   @c cone_outer_angle (degrees), @c cone_outer_gain, @c cone_outer_cutoff,
 *   @c spread, @c air_absorption_cutoff and @c air_absorption_distance
 *   (core/audio/audio_spatial.hpp), the read-only @c doppler_rate and
 *   @c velocity, and @c set_velocity(v), @c clear_velocity() and
 *   @c reset_velocity() (an explicit velocity, measuring again, a
 *   teleport), @c apparent_position, @c propagated and
 *   @c propagation_weight (its path through portals from another room,
 *   runtime/components/audio_propagation.hpp); an audio event (the middleware's,
 *   runtime/components/audio_event_component.hpp): @c play(), @c stop(),
 *   @c set_parameter(name, value), @c parameter(name) (@c nil when it holds
 *   none), the read-only @c playing, @c event and @c volume.
 * - @c input — @c is_action_down(name), @c was_action_pressed(name),
 *   @c was_action_released(name), @c get_axis(name) (player 0), @c mouse_position(),
 *   @c mouse_delta(), @c mouse_wheel_delta(), over the actions and axes
 *   bound through @c core::input; @c touches(), the fingers on the window
 *   during the last frame, each a table of @c id, @c position, @c delta,
 *   @c pressed and @c released, and @c touch_drives_mouse() /
 *   @c set_touch_drives_mouse(b), whether the first finger moves the
 *   cursor for gameplay; @c bind_action(name, bindings) and
 *   @c bind_axis(name, bindings) register one for every player, from a
 *   list of binding strings (@c "key:w", @c "gamepad_axis:left_y-",
 *   @c "key_pair:a,d", the grammar of settings.json's @c input.bindings,
 *   which still replaces the list) — an axis' entry may be a table holding
 *   the string with a @c dead_zone and a @c scale; @c mouse_sensitivity()
 *   and @c mouse_reversed(), the mouse-look settings; @c max_players(), @c assign_keyboard(n),
 *   @c assign_mouse(n), @c keyboard_player(), @c mouse_player(); and
 *   @c player(n), an @c input_player handle over local player @c n (errors
 *   for @c n outside @c [0, max_players())) with @c action(name),
 *   @c pressed(name), @c released(name), @c axis(name) (that player's own,
 *   evaluated only from the devices assigned to it), @c assign_gamepad(id),
 *   @c unassign_gamepad(), @c gamepad_id() (@c nil when none), @c listen(name,
 *   is_axis) (rebinds @c name to the next input one of the player's own
 *   devices reports; poll @c listening() rather than a callback, since the
 *   capture can land long after the script that started it returned),
 *   @c cancel_listen() and @c reset_bindings() (drops the player's rebinds,
 *   back to the bindings every player shares); @c save_bindings() writes
 *   every player's rebinds where the engine reads them back at start
 *   (@c runtime::input_bindings_file; false when it cannot), the rebinds
 *   read from there whose action is not bound yet among them; and
 *   @c simulate, input pressed by the script as a
 *   player presses it (core/input_simulation.hpp), queued on the event bus
 *   and taken in the next frame's input stage by the actions, the device
 *   used last, a pending listen and the UI: @c press(control[, gamepad])
 *   and @c release(control[, gamepad]) (a binding string, a key, a mouse
 *   button at the pointer's place, or a virtual gamepad's button or axis;
 *   false for a gamepad control without a connected virtual gamepad; a
 *   control let go in the frame it was pressed reaches no reader that polls
 *   whether it is down, the UI's navigation among them), @c axis(axis,
 *   value, gamepad) (@c "gamepad_axis:left_x"), @c text(utf8),
 *   @c mouse_move(x, y) (a point of the drawable, in pixels, as @c ui.click
 *   takes it; its motion, and the wheel's, reach @c mouse_delta() and
 *   @c mouse_wheel_delta() a frame after a device's), @c wheel(dx, dy), @c connect_gamepad([family]) (a virtual
 *   gamepad, @c "xbox" by default, which the first player without a pad
 *   takes; returns its id) and @c disconnect_gamepad(id); a value that is
 *   not a finite number is an error. What a script pressed and has not let
 *   go of, and the gamepads it connected, are let go of when it goes (its
 *   node destroyed, its scene unloaded) or an error stops it; a
 *   document's animation handlers press as the behaviour that played the
 *   animation, and run no more once it has gone or stopped, and a
 *   behaviour tree's Lua leaf presses as itself, let go of as its tree goes
 *   or it fails. What a utility input, an environment query's callback, a
 *   replicator's simulation or a document's handler set outside a
 *   behaviour (@c ui:play from a Lua leaf, say) presses has no owner and is
 *   let go of only as the script host quits.
 * - @c physics — @c raycast(origin, direction, max_distance[, layer_mask[,
 *   include_triggers]]) (a table with @c node, @c point, @c normal,
 *   @c distance and @c trigger for the closest body hit, or @c nil);
 *   @c overlap_sphere(center, radius[, layer_mask[, include_triggers]]) and
 *   @c overlap_box(center, half_extents[, rotation[, layer_mask[,
 *   include_triggers]]]) and @c overlap_capsule(center, radius,
 *   half_height[, rotation[, layer_mask[, include_triggers]]]) (the nodes
 *   whose bodies overlap, in the order their bodies were registered);
 *   @c sphere_cast(center, radius, direction, max_distance[, layer_mask[,
 *   include_triggers]]), @c box_cast(center, half_extents, rotation,
 *   direction, max_distance[, ...]) and @c capsule_cast(center, radius,
 *   half_height, rotation, direction, max_distance[, ...]) (the first body
 *   the shape meets moving along @p direction, as @c raycast's table, at
 *   distance 0 for one it starts out touching; @p rotation may be @c nil;
 *   a capsule runs along its rotation's local z); @c layer(name) (the
 *   collision layer of that name in the physics settings, or @c nil),
 *   @c mask(...) (the layer mask of the layers given by name or number) and
 *   @c layers_collide(a, b) (whether the collision matrix lets the two
 *   layers meet); @c all_layers. A layer mask has bit @c 1 << layer set for
 *   each collider @c layer it sees; triggers are left out unless asked for.
 *   The queries see the bodies as of the last fixed step. A collider's
 *   @c material field is its physics material's path, @c "" for none.
 * - @c navigation — the navigation mesh a @c "navmesh" component gives its
 *   scene, built from the scene's colliders
 *   (runtime/navigation/navigation_world.hpp): @c ready([agent_type]);
 *   @c find_path(from, to[, filter]) (the points of the path, or @c nil;
 *   to a streamed world's cell that is not loaded, the walk over the loaded
 *   mesh and then the coarse route's portals and the destination);
 *   @c plan_path(from, to[, filter]) (a table of the path's @c points, how
 *   many of them are @c detailed, walked over the loaded mesh before a
 *   streamed world's coarse route, and whether it is @c complete and
 *   @c ends_unloaded, on a cell that is not loaded, or @c nil);
 *   @c nearest(point[, filter]) (the mesh's nearest point, or @c nil);
 *   @c raycast(from, to[, filter]) (where a walk over the mesh meets a
 *   wall or a polygon the filter leaves out, or @c nil when it reaches
 *   @p to); a filter is a table, every key optional: @c agent_type (the
 *   agent type whose mesh it walks), @c include and @c exclude (lists of
 *   flag names a polygon must carry one of, and may carry none of) and
 *   @c costs (area names to the cost each puts in place of the settings');
 *   @c find_flying_path(from, to) (the points of a path through the
 *   navigation volume that holds both, a @c "nav_volume" component's, or
 *   @c nil); @c volume_ready([point]) (whether a volume is built, one that
 *   holds @p point when it is given); @c bake_volume(node, path) (writes the
 *   volume of @p node's @c "nav_volume" component, built as it is now, to the
 *   VFS path @p path, a @c .navvolume its @c baked field names, and returns
 *   its node count; an error when the node has none or the file is not
 *   written); @c rebuild(); @c set_debug_draw(enabled)
 *   and @c debug_draw() (the mesh, its links and the agents' paths, in
 *   tools builds); @c bake(path) (writes the mesh, baked, to the VFS path
 *   @p path, a @c .navmesh a @c "navmesh" component's @c baked names, and
 *   returns its tile count; an error when there is no mesh or the file is
 *   not written). An agent is a node with a @c "nav_agent" component,
 *   driven through its handle's methods (above).
 * - @c gameplay — the gameplay framework (runtime/gameplay/game_framework.hpp):
 *   @c started() (whether a game mode runs), @c mode() (its node, or
 *   @c nil), @c state() (the game state: @c phase, a string, readable and
 *   assignable, @c elapsed, the seconds of game time since the mode
 *   started, and @c values, a blackboard as a behaviour tree's), the
 *   players (@c player_count(), @c player(index) — 0-based, @c nil past the
 *   last — @c players(), @c add_player(), @c controller_of(node), the
 *   player possessing a pawn or @c nil, and @c start_players(), which
 *   possesses the pawns set to auto-possess and, with a pawn prefab,
 *   spawns the players still without one), @c spawn_points([tag]) (the enabled spawn points, with
 *   that tag when given) and @c spawn(player[, point[, prefab]]) (spawns
 *   the player's pawn at @p point, or where the game mode chooses, and
 *   returns it, or @c nil); and the camera manager: @c view_target() (the
 *   camera node the view follows, or @c nil), @c set_view_target(node[,
 *   seconds[, easing]]) (blends the view to @p node's camera over
 *   @p seconds, a cut without, along the easing curve named as
 *   core::math::easing_name names it, @c "in_out_cubic" by default; an
 *   unknown curve is an error; @c nil hands the view back to the scene's
 *   cameras), @c blending(), @c blend_progress() and @c blend_alpha()
 *   (the blend's share of its time, and of its way along the curve, 1
 *   with no blend), @c view() (a table of @c position, @c rotation, @c fov,
 *   @c near and @c far: the view last given, @c nil before the first view
 *   target) and @c camera() (the
 *   node whose camera draws the view, or @c nil). A player has @c index
 *   and @c pawn(), @c possess(node) (false when the game mode refuses it
 *   or the node is gone), @c unpossess(), @c spawn([point[, prefab]]),
 *   @c input() and @c set_input(table) (the input actions its controller
 *   reads: @c move_x, @c move_y, @c look_x, @c look_y and @c actions, a list
 *   of names). A game mode written in Lua is the script on the game mode's
 *   node (runtime/scripting/script_game_rules.hpp), whose functions
 *   @c on_game_start(), @c on_game_end(), @c can_possess(player, pawn),
 *   @c on_possessed(player, pawn), @c on_unpossessed(player, pawn),
 *   @c choose_spawn_point(player, candidates), @c make_pawn(player, point,
 *   prefab) and @c on_player_spawned(player, pawn) answer the framework's
 *   rules hooks; a hook it lacks, or one that returns @c nil, keeps the
 *   default rules.
 * - @c perception — with the engine's physics, AI perception
 *   (runtime/ai/perception.hpp): @c noise(position, radius[, source])
 *   makes a noise the @c "perception" components within @p radius (and
 *   their hearing range) hear at their next update, not heard by
 *   @p source's own (a node; another value is an error);
 *   @c set_debug_draw(enabled) and @c debug_draw() (the seers' views and
 *   hearing, in tools builds).
 * - @c smart_objects — the slots of smart objects
 *   (runtime/ai/smart_objects.hpp): @c find(options) (the slots free to
 *   claim that offer @c options.action and carry @c options.tags, a table or
 *   a comma-separated string, within @c options.radius of
 *   @c options.position, the nearest first, at most @c options.max, each a
 *   table of @c object, @c slot, @c position and @c distance),
 *   @c claim(slot, user[, action]) (the claim's id, or @c nil), @c use(id),
 *   @c release(id), @c release_all(user), @c claim_on(slot), @c user(id),
 *   @c offered(slot), and @c set_debug_draw(enabled) and @c debug_draw().
 * - @c ai — environment queries (runtime/ai/env_query.hpp):
 *   @c query(path, owner, callback) runs the @c .envquery.json @p path
 *   names for the node @p owner, its contexts read from @p owner's
 *   behaviour tree (or else state tree) blackboard, and returns its id; once its tests are done,
 *   over the coming frames, @p callback is called with a list of
 *   candidates, the best first, each a table of @c position, @c node (for
 *   a node, else nil) and @c score (empty when it finds nothing); a query
 *   whose owner is destroyed is dropped without a call. @c cancel(id) drops
 *   one (false when it is not running), @c running(id) says whether it
 *   still runs, and @c set_debug_draw(enabled) and @c debug_draw() draw the
 *   candidates of each finished query in tools builds. Utility scoring
 *   (runtime/ai/utility.hpp): @c score(owner, options[, board]) scores a
 *   list of options, each a table of @c name, @c weight and
 *   @c considerations as a utility asset's (assets/utility_asset.hpp), for
 *   the node @p owner against its behaviour tree (or else state tree)
 *   blackboard, or @p board, and returns the best option's name (nil when
 *   none scores above 0) and a table of each one's score by name;
 *   @c register_input(name, function) registers a utility input written in
 *   Lua, called with the agent and its blackboard and returning a number,
 *   a boolean or nil, which the host unregisters as it closes, and
 *   @c unregister_input(name) removes one. @c log(node, text)
 *   logs a line about @p node in the engine's AI recorder
 *   (runtime/ai/ai_recorder.hpp), on the frame being recorded, and returns
 *   whether a recorder took it (one runs in tools builds alone).
 * - @c events — @c on(name, function) subscribes @p function to the event
 *   @p name and returns the subscription's id; it is called from a hook, and
 *   the subscription belongs to that behaviour, so it goes when the
 *   behaviour's script does (the behaviour is destroyed, or given another
 *   script). @c off(id) cancels one (false when there is none).
 *   @c emit(name[, payload]) calls every listener of a custom event at
 *   once, in the order they subscribed, with @p payload (any value, a table
 *   say); an error in a listener stops its behaviour. The engine emits
 *   @c "quit" (no payload), @c "audio_unlocked" (no payload: the audio
 *   output plays, in a browser after the first click, key or touch; once),
 *   @c "key_down" (@c key, @c layout_key — the
 *   key names input bindings use — and @c repeat), @c "key_up" (@c key,
 *   @c layout_key), @c "mouse_down" and @c "mouse_up" (@c button,
 *   @c x, @c y in window points), in the frame's input stage, and
 *   @c "scene_loaded" (see @c scenes), @c "locale_changed"
 *   (@c locale, @c previous; see @c localization), @c "chunk_mounted"
 *   (@c name; see @c content), @c "data_layer_streamed" (@c name,
 *   @c state; see @c world), @c "music_beat" and @c "music_bar"
 *   (@c state, @c bar, @c beat for a beat, @c frame; see @c music),
 *   @c "dialogue_line_started" (@c id, @c line, @c channel, @c speaker,
 *   @c text, @c duration, @c elapsed, @c relocalized),
 *   @c "dialogue_line_finished" (@c id, @c line, @c channel),
 *   @c "dialogue_line_interrupted" (those and @c by; see @c dialogue),
 *   @c "app_suspended" and @c "app_resumed" (no payload: the window
 *   hidden or minimised, which stops game time and the audio, and back),
 *   and @c "fullscreen_changed" (@c fullscreen) and @c "pointer_lock_lost"
 *   (the user left relative mouse mode; see @c window); a script cannot
 *   emit those.
 * - @c music (with the engine's audio) — interactive music
 *   (runtime/music_player.hpp): @c play(path, state), @c set_state(state),
 *   @c state(), @c playing(), @c stop([seconds]), @c set_parameter(name,
 *   value), @c parameter(name), @c stinger(name) (the mix frame it starts
 *   on, or @c nil), @c beat_frames() and @c frame() (the mix's clock).
 * - @c dialogue (with the engine's audio) — spoken lines
 *   (runtime/dialogue.hpp): @c say(id[, options]) says a line, from
 *   @c options.node (spatially) or in no place, on @c options.channel or the
 *   line's own, at @c options.gain, within @c options.min_distance and
 *   @c options.max_distance, and returns the play's id (@c nil for a line
 *   dropped); @c stop([channel]) fades out a channel's line and drops its
 *   queue (every channel's without one); @c current([channel]) and
 *   @c queued([channel]) read a channel (@c "main" by default).
 * - @c net (with the engine's networking) — servers and clients on the
 *   network transport (core/net/transport.hpp), made by the engine's
 *   network hub with the project's @c networking settings (the shared key,
 *   the timeout and the simulated conditions) and updated by it every
 *   frame, before the scripts' updates: @c host([options]) starts a server
 *   on @c options.address (@c "127.0.0.1" by default) and @c options.port
 *   (0, a free one, by default) for up to @c options.max_clients clients
 *   (8), and @c join(address[, options]) starts connecting a client to
 *   @c "address:port" as @c options.id (a random id by default); either
 *   raises when it cannot. A server has @c port(), @c address(),
 *   @c running(), @c connected_count(), @c connected(peer),
 *   @c client_id(peer), @c send(peer, data[, delivery]) and
 *   @c broadcast(data[, delivery]) (false, or the number sent to, when a
 *   payload is too large for its channel or a queue is full),
 *   @c receive() (the next message, @c {peer, data, delivery}, or @c nil),
 *   @c poll() (the next client to connect or leave, @c {event, peer, id},
 *   @c event @c "connected" or @c "disconnected", or @c nil),
 *   @c stats(peer), @c set_conditions(conditions), @c disconnect(peer) and
 *   @c close(); a client has @c status() (@c "connecting",
 *   @c "connected", @c "failed" or @c "disconnected"), @c failure(),
 *   @c send(data[, delivery]), @c receive() (@c {data, delivery} or
 *   @c nil), @c stats(), @c set_conditions(conditions) and @c close(). A
 *   peer is a client's slot on its server; data is a Lua string (any
 *   bytes); a delivery is @c "reliable" (the default: once, in order, up to
 *   256 KiB) or @c "unreliable" (at most 1 KiB, maybe lost); a link's
 *   stats are @c rtt_ms, @c min_rtt_ms, @c jitter_ms,
 *   @c packet_loss_percent, @c sent_kbps, @c received_kbps, @c acked_kbps
 *   and the @c packets_sent, @c packets_received and @c packets_acked;
 *   conditions are a table of @c latency_ms, @c jitter_ms, @c loss_percent
 *   and @c duplicate_percent. @c totals() sums every open server's and
 *   client's traffic. A server or client stays open while the script holds
 *   it (close it in @c on_destroy), and a closed one raises an error.
 * - UI widgets — @c node:add_panel([props]) (a flat rectangle; @c size, a
 *   @c vec2 in pixels, 100 by 100 by default) and @c node:add_label(props)
 *   (text; @c font, the VFS path of a TrueType font or a font asset, the
 *   engine's built-in font, @c engine:/fonts/DejaVuSans-ascii.ttf, by
 *   default; @c font_size in pixels, 16 by default, and @c text, or
 *   @c text_key, the key of its text in the current locale, which the
 *   label then follows; see @c localization) give a
 *   node the widget it draws over the frame and return a handle to it;
 *   both take @c anchor and
 *   @c pivot (a @c vec2 of fractions, or a name: @c "top_left", @c "top",
 *   @c "top_right", @c "left", @c "center", @c "right", @c "bottom_left",
 *   @c "bottom", @c "bottom_right"), @c position (pixels from the anchor),
 *   @c rotation (radians) and @c color (a @c vec4 in [0, 1]). A widget is
 *   placed by its layout in the drawable, not by its node; a widget on a
 *   node created later paints over it, and one on a disabled node is
 *   hidden. @c node:ui() is the node's widget, or @c nil. A widget handle has
 *   @c kind (@c "panel" or @c "label"), @c color, @c position, @c anchor,
 *   @c pivot and @c rotation; a panel's @c size; a label's @c text
 *   (setting it stops the label following its text key), @c text_key
 *   (setting it shows the key's text and follows the locale; @c "" stops
 *   following), @c font_size, @c rich (the text read as markup:
 *   @c [b], @c [i], @c [color=...], @c [size=...], @c [icon=...],
 *   rendering_engine/ui/rich_text.hpp) and @c width (read only); @c node
 *   and @c valid();
 *   @c set_clip(rect) clips the widget to a rect of the drawable placed as
 *   a top-level widget is (@c anchor, @c pivot, @c position and @c size),
 *   the viewport of a scroll view, and @c set_clip(nil) unclips it;
 *   a widget of a UI document has @c add_class(name), @c remove_class(name)
 *   and @c has_class(name), the classes its document's stylesheets match,
 *   @c set_state(state, on) and @c has_state(state), its states
 *   (@c "hover", @c "pressed", @c "focus", @c "disabled", @c "selected"),
 *   and @c disabled, its @c :disabled state, each change restyling it
 *   before the next frame; @c on(event, function(value, widget)), called
 *   on each @c "click" (a button or toggle), @c "value_changed" (a toggle,
 *   slider, progress bar or tab view) or @c "bind" (a list view's row,
 *   named @c widget, now shows item @c value, counted from 0), or a text
 *   field's @c "text_changed" and @c "submit" (Enter), whose @c value is
 *   the field's text, whether the pointer, the keyboard or code caused it,
 *   or @c on(event, function(event) [, capture]) with an input event's
 *   name (runtime/ui_events.hpp: @c "pointer_down", @c "drag",
 *   @c "key_down", ...), called with the event, lent for the call, as it
 *   reaches the widget and bubbles back up from one inside it (with
 *   @c capture, on its way down), whose @c stop(), @c prevent_default()
 *   and @c capture_pointer() steer it;
 *   a text field's @c text (setting it fires @c "text_changed"),
 *   @c focus() and @c blur(), which give it the keyboard and take it, and
 *   @c focused; @c scroll, a scroll or list view's offset,
 *   @c items, a list view's count of items, @c open() and @c close(),
 *   which open and close a dropdown or a dialog, and @c is_open,
 *   @c click(), which clicks it as the pointer does, and @c value, a
 *   toggle's, slider's or progress bar's value, setting it firing
 *   @c "value_changed"; the pointer goes to the topmost such widget under
 *   it (runtime/ui_pointer.hpp), and an @c on_click to the topmost widget
 *   under it that has one; and
 *   @c on_click(function) and @c on_hover(function(over)), deprecated for
 *   @c on("click") and @c on("pointer_enter") / @c on("pointer_leave") (@c nil clears
 *   it), set from a hook and belonging to that behaviour, as an event
 *   subscription does: called from the mouse events, in the frame's input
 *   stage, so they keep working while the game is paused. Widgets need a
 *   running engine (a window and a renderer). @c node:ui_panel() is the
 *   node's world panel (@c runtime::ui_panel_component), or @c nil: its
 *   settings as fields (@c document, @c width, @c height, @c size and
 *   @c scale, each above 0, @c lit, @c two_sided, @c background, @c font,
 *   and @c world_size, read only), @c ui(), the @c ui_document it shows,
 *   @c rebuild(), which builds it again from its settings, and
 *   @c activate() and @c deactivate(), which give the focus and the
 *   navigation (a gamepad's) to the panel's widgets and back to the
 *   screen's (@c activate() is false for a hidden panel; under a modal
 *   screen the focus stays on the screen until it is popped), and
 *   @c active, true while the panel is activated and shows, a modal
 *   screen over it or not;
 *   its widgets take the pointer through the ray of the camera whose view
 *   holds it (runtime/ui_world_pointer.hpp) and hear it through
 *   their events (@c widget:on), and take no @c on_click or @c on_hover.
 *   @c ui.set_world_pointer(mode) makes that ray follow the pointer
 *   (@c "pointer", the default), the screen's centre (@c "crosshair") or
 *   nothing (@c "off"), and @c ui.world_pointer() names it;
 *   @c ui.move_ray(origin, direction), @c ui.press_ray and
 *   @c ui.release_ray move, press and release a pointer along a ray in the
 *   world, a gaze's or a hand's, and @c ui.click_ray(origin, direction)
 *   presses and releases along it, returning the @c ui_panel it met, or
 *   @c nil.
 *   @c node:ui_anchor() is the document shown on the screen at the node's
 *   place in the world (@c runtime::ui_anchor_component), or @c nil:
 *   @c pivot, @c offset, @c reference_distance, @c max_distance,
 *   @c clamp_to_edge and @c occlusion as fields, @c visible, @c clamped,
 *   @c occluded, @c scale, @c opacity and @c screen_point read only,
 *   @c ui(), the @c ui_document it shows, and @c rebuild(). @c node:load_ui(path [, options])
 *   builds a UI document (a @c .ui.json file the editor's UI designer
 *   writes; @c rendering_engine/ui/document.hpp) as nodes under the node,
 *   one per widget, named as the widgets are (@c runtime::instantiate_ui;
 *   @c options.font is the font of a label the document gives none, and
 *   without one such a label has no text), and returns a @c ui_document:
 *   @c widget(name), the widget of a panel or label, @c node(name), the
 *   widget's node, both @c nil for an unknown name, @c names(), every
 *   name in paint order, so a script binds its callbacks by name, and
 *   @c set_theme(path), which swaps the document's theme for a stylesheet
 *   (a @c .uistyle file), last in its cascade, @c nil or @c "" dropping it,
 *   and @c set_view_model(model), which binds the document's widgets to a
 *   view model @c ui.view_model{...} made (a table of the fields given,
 *   whose writes, its nested tables' too, update the widgets bound to them
 *   before the next frame, an array of tables among them being a collection
 *   a list or a container's rows bind to; runtime/ui_binding.hpp), @c nil
 *   unbinding them.
 *   @c play(name [, options]) plays one of the document's keyframed
 *   animations (its @c animations, or a @c .uianim.json file's added with
 *   @c load_animations(path); rendering_engine/ui/ui_animation.hpp) on real
 *   time, with @c speed, @c reverse, @c loop, @c on_event(name) and
 *   @c on_finished(); @c stop(name) puts its widgets' styles back and
 *   @c is_playing(name) asks; the global @c ui.set_reduced_motion(on) and
 *   @c ui.reduced_motion() send every transition and animation to its end
 *   at once. @c ui.accessibility_tree() reads the accessibility tree of the
 *   UI shown (runtime/ui_accessibility.hpp): its @c nodes (each with its
 *   @c id, @c role, @c name, @c description, @c value, its range, its
 *   states, its @c widget, its @c parent and its @c children),
 *   @c by_widget, @c by_id, @c roots, @c focus_order, @c focused and
 *   @c revision.
 * - @c settings — the engine's settings an options screen offers by key,
 *   @c "<section>.<field>" as the settings file nests them
 *   (@c "graphics.render_scale"), in the sections @c audio, @c graphics,
 *   @c localization, @c post, @c shadows, @c ui and @c window alone, but
 *   for the developer's switches among them (the device and its debugging,
 *   the path tracer, the debug views, the headless and threading switches;
 *   the other sections, the diagnostics' files, the scripts' own limits,
 *   the content root and the network key among them, stay out of a
 *   script's reach too):
 *   @c get(key) (a boolean, a number or a string; an error for an unknown
 *   key or one of another section), @c set(key, value) (held to the field's
 *   type and range as a settings file's value is; false, logged, when
 *   refused) and @c save(section) (writes the fields of the section @c set
 *   changed into the user's settings file, keeping the rest of it and
 *   replacing it in one step, which the next start reads; false when there
 *   is none or it does not read). A change reaches what reads the
 *   settings as it runs; what reads them as it starts (the renderer's
 *   scale, the window's size, the audio's buses: @c audio.save_settings
 *   saves those) takes it at the next start.
 * - @c accessibility — what a screen reader says
 *   (runtime/accessibility_bridge.hpp): @c announce(text, [politeness]),
 *   @c "polite" (the default: said when the reader is idle) or
 *   @c "assertive" (said at once).
 * - @c localization — the game's text in every locale its string tables
 *   hold (runtime/localization.hpp): @c text(key), the key's text in the
 *   current locale, else the default locale's, else the key itself;
 *   @c has(key); @c locale() and @c default_locale(), normalised
 *   (@c "pt-br"); @c locales(), the locales the tables hold; and
 *   @c set_locale(tag), which shows another locale at once: every label
 *   with a @c text_key takes its text in it, then @c "locale_changed" is
 *   emitted. An invalid tag is an error.
 * - @c content — the project's content chunks (runtime/content_chunks.hpp):
 *   @c chunks(), each @c {name, requires, ships, installed, owned,
 *   mounted}; @c is_installed(name), @c is_owned(name) and
 *   @c is_mounted(name); and @c mount(name), which mounts an installed,
 *   owned chunk whose requirements are mounted and emits
 *   @c "chunk_mounted", returning true, or false and the reason; and
 *   @c version(), the version the base content is at with its content
 *   patches mounted, or nil when it names none.
 * - @c crowd — the mass crowds (runtime/crowd/crowd_world.hpp), agents
 *   kept outside the scene graph and moved every frame of game time:
 *   @c add_archetype{name, radius, max_speed, max_acceleration,
 *   arrival_radius}, returning its id, and @c archetype(name); an agent,
 *   an integer handle that reads as gone once it is despawned, from
 *   @c spawn(archetype, position) or @c spawn_many(archetype, positions)
 *   (an archetype by its name or id); @c despawn(agent), @c clear(),
 *   @c alive(agent) and @c count([archetype]); @c set_goal(agent, goal),
 *   @c clear_goal(agent) and @c place(agent, position); @c set_lane(agent,
 *   lane) and @c set_flow(agent, field), nil stopping it;
 *   @c set_level(agent, "full" | "reduced" | "minimal"); @c get(agent),
 *   @c {archetype, position, velocity, movement, goal, arrived, lane,
 *   lane_distance, flow, level} or nil, @c position(agent),
 *   @c velocity(agent) and @c arrived(agent); @c query(position, radius[,
 *   archetype]), the agents within the radius in handle order; the lanes
 *   (runtime/crowd/lane_network.hpp), @c add_lane(points[, {width,
 *   speed_limit}]), returning its id, @c remove_lane(lane), @c lanes(),
 *   @c lane_next(lane), @c lane_length(lane) and @c lane_of(node), the lane
 *   a node's @c crowd_lane component made; the flow fields
 *   (runtime/crowd/flow_field.hpp), @c flow_field{goal, min, max,
 *   cell_size, navigation, blocked}, over an open grid or, with
 *   @c navigation, the navigation mesh's, with @c blocked boxes
 *   (@c {min, max}), returning its id, and @c remove_flow_field(field);
 *   @c set_avoidance{enabled, margin, strength, iterations} and
 *   @c avoidance(); @c set_debug_draw(enabled) and @c debug_draw(); the
 *   levels of detail, @c set_lod{automatic, follow_players,
 *   reduced_distance, minimal_distance, margin, reduced_interval,
 *   minimal_interval} and @c lod(), and where they measure from,
 *   @c set_viewers(positions) and @c viewers(); and the promotion,
 *   @c set_promotion{automatic, promote_distance, demote_distance,
 *   max_promoted} and @c promotion(), @c promote(agent), the node it
 *   became or nil, @c demote(agent), @c promoted_node(agent),
 *   @c promoted_count() and @c agent_of(node), the agent a promoted node
 *   stands for; an archetype's @c promoted_prefab and @c promoted_tree make
 *   its promoted nodes.
 * - @c world — the streamed world (runtime/world_streaming.hpp):
 *   @c load(reference), which loads the world file a GUID or path names in
 *   place of any world, at the next update, and returns false (logged)
 *   when it cannot be read or parsed; @c partition(path), which sorts the
 *   objects of a world edited as one into its cells and persistent level
 *   and writes them and the world file (assets/world_partition.hpp), an
 *   error without loose content; @c unload(); @c loaded(), whether a
 *   world is loaded or asked for; @c add_source(position, radius, options),
 *   a streaming source with no node (@c options: @c activation_radius,
 *   @c priority), returning its id, which @c move_source(id, position),
 *   @c set_source(id, radius, options) and @c remove_source(id) take;
 *   @c cells(), every cell in the world's
 *   order as a table of @c name, @c grid (the name of the grid it streams
 *   on), @c scene (the name of the scene it loads
 *   as, @c "world:<name>"), @c state (@c "unloaded", @c "reading",
 *   @c "parsing", @c "ready", @c "loaded" or @c "failed"; @c "loaded"
 *   for an instantiated cell, activated or not), @c activated (whether it
 *   is loaded and activated, so it runs and draws), @c priority (the
 *   highest of the sources within reach of it), @c hlod (its
 *   HLOD's state, the same names; @c "loaded" while it is drawn), @c gap
 *   (how far it lies outside the nearest streaming source's reach on its
 *   grid) and
 *   its box's @c min and @c max; and @c stats(), the streamer's @c ms (its last
 *   update's main-thread time), @c peak_ms, @c loaded, @c activated, @c pending,
 *   @c hlods, @c peak_hlods, @c peak_loaded, @c cells_loaded,
 *   @c cells_unloaded, @c sources, @c parts, @c parts_activated, @c hlod_nodes
 *   and @c grids, each grid's @c name, @c ms, @c peak_ms,
 *   @c loaded, @c activated, @c pending and @c peak_loaded in the world's
 *   order; @c set_layer(name, state), which sets a data layer of the world
 *   loaded or asked for to @c "unloaded", @c "loaded" or @c "activated"
 *   (false for a layer it has not), its parts following from the next
 *   update and @c "data_layer_streamed" emitted once they settle; and
 *   @c layer(name), a data layer's state, or nil for one it has not.
 * - @c time_of_day — the date, time and place of the loaded scenes' time of
 *   day (runtime/components/time_of_day_component.hpp), in UTC and degrees:
 *   @c date() (@c "2024-06-21") and @c set_date(date), which keeps the
 *   hours; @c hours() since midnight and @c set_hours(hours), which keeps the
 *   date, 24 being the next midnight; @c scale(), the seconds that pass per
 *   second of game time, and @c set_scale(scale), 0 holding the time;
 *   @c place(), the latitude and the longitude, and @c set_place(latitude,
 *   longitude); and @c sun() and @c moon(), where they stand, as tables of
 *   @c direction (the unit vector to it, +X east, +Y north), @c altitude and
 *   @c azimuth (clockwise from north), the moon's with its @c distance in
 *   kilometres, its @c phase (0 new, 0.25 first quarter, 0.5 full, 0.75 last
 *   quarter) and its @c illuminated_fraction. While no loaded scene has a
 *   time of day the readers give nil and the setters false; a value out of
 *   range is an error. A change turns the lights in the same frame.
 * - @c render — the renderer's scene-wide settings: @c set_fog(settings)
 *   sets the distance fog from a table (@c mode, @c "linear" by default,
 *   @c "exponential" or @c "none"; @c color, a linear @c vec3; @c near and
 *   @c far for linear fog; @c density for exponential fog; and the height
 *   fog's @c height_density, @c height_falloff and @c reference_height),
 *   each entry left out keeping the engine's default, and @c set_fog(nil)
 *   turns it off; @c create_sky([settings]) builds an image-based-lighting
 *   environment from the procedural sky of
 *   rendering_engine/lighting/procedural_sky.hpp (@c horizon, @c zenith,
 *   @c ground, @c zenith_exponent, @c ground_exponent, @c sun_direction,
 *   @c sun_color, @c sun_sharpness, @c sun_intensity, @c glow_sharpness,
 *   @c glow_intensity and @c face_size, 256 texels by default) and returns
 *   it; @c set_environment(environment) makes it the scene's background and
 *   lit materials' ambient, and @c set_environment(nil) clears it. The
 *   host keeps the environment set alive, so a script need not.
 *   @c create_texture(width, height) makes a render texture (@c width,
 *   @c height), which a camera's @c target renders into and
 *   @c material:set_texture samples; each of them keeps it alive. All of
 *   them need a running renderer. @c set_atmosphere(settings) draws the
 *   sky through the physically based atmosphere of
 *   rendering_engine/lighting/atmosphere.hpp, lit by the scene's first
 *   directional light, colours the directional lights by the air toward
 *   them, sees the scene through the air in front of it and lights the
 *   scene's ambient and reflections from it, in place of the environment
 *   @c set_environment sets (@c aerial_perspective,
 *   @c aerial_perspective_distance, @c planet_radius,
 *   @c atmosphere_height, @c rayleigh_scattering, @c rayleigh_scale_height,
 *   @c mie_scattering, @c mie_absorption, @c mie_scale_height,
 *   @c mie_anisotropy, @c ozone_absorption, @c ozone_center,
 *   @c ozone_width, @c ground_albedo, @c ground_height,
 *   @c sun_angular_radius, @c sun_disk_intensity, @c environment_size and
 *   @c environment_update_angle, each left out keeping the Earth's), and
 *   @c set_atmosphere(nil) turns it off. @c set_clouds(settings) draws a
 *   layer of volumetric clouds over the sky (rendering_engine/lighting/
 *   clouds.hpp: @c bottom, @c thickness, @c coverage, @c density,
 *   @c shape_scale, @c detail_scale, @c weather_scale, @c detail_strength,
 *   @c wind, a @c vec2, @c forward_scattering, @c back_scattering,
 *   @c back_weight, @c ambient_strength, @c fade_distance, @c max_distance,
 *   @c steps and @c light_steps, each left out keeping its default), and
 *   @c set_clouds(nil) turns it off.
 *   @c device() tells what the graphics device renders on, from
 *   rendering_engine/gpu/device.hpp's @c device_info: @c backend
 *   (@c "vulkan", @c "d3d12" or @c "metal"), @c software (a software
 *   rasterizer, WARP or lavapipe, whose GPU work runs on the CPU beside
 *   the engine's threads) and @c validation (the API's validation checks
 *   every call), or @c nil while the engine does not render; a script
 *   that checks a time budget reads it to know what the time stands for.
 * - @c wind — the wind of the loaded scenes (runtime/wind.hpp), which a
 *   @c "wind" component gives them and @c "wind_zone" components change
 *   around their nodes: @c at(position[, time]), its velocity at a world
 *   point in metres per second, now or at a time of the simulation's clock;
 *   @c level(position), how strongly it blows there from 0 to 1;
 *   @c set{direction, speed, gust_strength, gust_size, gust_turn,
 *   height_exponent, ground_height, seed}, which blows by them in place of
 *   the component, each left out keeping what the wind has now, and
 *   @c clear(), which gives it back; @c active(), @c settings() (@c nil
 *   without a wind) and @c time(), the clock it is read at.
 * - @c window — @c fullscreen() and @c set_fullscreen(b) (a browser enters
 *   fullscreen only from a click or key), @c relative_mouse() and
 *   @c set_relative_mouse(b) (the pointer lock, in a browser); without a
 *   window each reads off and asks for nothing.
 * - @c engine — @c quit() asks the engine to quit, as closing the window
 *   does: the frame loop ends after the frame (and @c "quit" reaches the
 *   listeners in the next input stage); @c environment(name) reads one of
 *   the engine's own environment variables, whose names start with
 *   @c ALPHAENGINE_ (@c nil when it is unset or empty), and nothing else of
 *   the process's environment.
 * - @c log — @c info, @c warn and @c error, each taking any values as
 *   @c print does, logged under the @c "script" category with the calling
 *   script's file and line; @c print is @c log.info.
 * - @c time — the engine clock, in seconds: @c delta (the frame's game time,
 *   scaled), @c unscaled_delta (real time), @c fixed_delta (the fixed step)
 *   and @c total (real time since start), read only; @c scale, the game time
 *   scale (0 pauses, 1 is real time), and @c paused, readable and
 *   assignable, both applying from the next frame. A paused game runs no
 *   script's @c on_fixed_update or @c on_update until it is resumed from
 *   outside — through the editor's time controls, say.
 *
 * **Lifetime.** A script never holds a pointer into the engine. A node
 * reaches it as a handle over the node's @ref node_handle
 * (@ref node::handle), a scene as one over its root's, and a
 * component as a handle over its node that looks the component up on every
 * use. A destroyed node reports @c valid() false, and any other use of it —
 * or of a component its node no longer has — raises an error in the script
 * rather than touching freed memory.
 *
 * **Serialization.** The type is registered as @c "lua_behavior": its
 * @c script field is the VFS path, set before the behaviour attaches, and
 * every declared property is a field of its own (see
 * @c type_info::instance_fields), so a scene file can attach a scripted
 * behaviour and tune it, and a save writes it back. An entry whose script
 * does not load is kept as a placeholder.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <runtime/behavior.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scripting/script_host.hpp>

namespace runtime
{
    /** @brief What a visual script's instance has run: see @ref lua_behavior::read_visual_script_trace. */
    struct visual_script_trace
    {
        /** @brief How many nodes the instance has run, the step the latest one ran at. */
        std::uint64_t step{0};
        /** @brief Each node that has run, by id, with the step it last ran at. */
        std::vector<std::pair<std::string, std::uint64_t>> nodes;
    };

    /**
     * @brief A behaviour that runs a Lua script; see the file notes.
     *
     * Runs its scripts on the script host it is made with (the engine's,
     * @c engine_services::scripts), which must be up whenever it is given a
     * script. Main-thread-only, like every behaviour.
     */
    struct ALPHA_API lua_behavior final : behavior
    {
        /** @brief The per-behaviour Lua side, defined by the scripting implementation. */
        struct instance;

        /**
         * @brief A behaviour with no script yet (see @ref set_script); it does
         *        nothing. Without a @p host it can load none.
         */
        explicit lua_behavior(script_host* host = nullptr);

        /** @brief A behaviour running the script at the VFS path @p script on @p host (see @ref set_script). */
        lua_behavior(script_host& host, std::string script);

        ~lua_behavior() override;

        lua_behavior(const lua_behavior&) = delete;
        lua_behavior& operator=(const lua_behavior&) = delete;
        lua_behavior(lua_behavior&&) = delete;
        lua_behavior& operator=(lua_behavior&&) = delete;

        /** @brief The VFS path of the script, as given (normalised); empty for none. */
        const std::string& script() const noexcept;

        /**
         * @brief Runs the script at the VFS path @p script from now on (an
         *        empty path runs none); false, with the error logged, when it
         *        does not load, or when the behaviour has no script host.
         *
         * Meant for before the behaviour attaches: its @c self starts over
         * from the script's property defaults. On an attached behaviour the
         * old script is ended as if destroyed (@c on_disable, @c on_destroy)
         * and the new one started (@c on_enable, and @c on_start before its
         * next update). A script that does not load leaves the behaviour
         * idle until a hot reload brings it in.
         */
        bool set_script(std::string script);

        /** @brief True when the script has loaded and this behaviour is bound to it. */
        bool is_loaded() const noexcept;

        /** @brief True when an error in the script has stopped this behaviour. */
        bool has_failed() const noexcept;

        /**
         * @brief One field per property the script declares, in name order,
         *        reading and writing this behaviour's @c self; empty until
         *        the script has loaded.
         *
         * The field's kind follows the property's default: @c boolean,
         * @c number, @c string, @c vec2, @c vec3, @c vec4 or @c quat. Their
         * accessors take this behaviour, as @c type_info::instance_fields
         * requires.
         */
        std::vector<field_info> property_fields() const;

        /**
         * @brief The value of the property @p name in @c self, or its default
         *        when @c self holds something of another kind;
         *        @c std::nullopt when the script declares no such property.
         */
        std::optional<field_value> property(std::string_view name) const;

        /**
         * @brief What the visual script this behaviour runs
         *        (assets/visual_script.hpp) has run: the instance's step
         *        count and the step at which each node of a flow last ran
         *        (an event when it fired), for a tool to show while the game
         *        plays; @c std::nullopt when it runs no visual script, or
         *        none that has loaded. Its variables are its properties.
         */
        std::optional<visual_script_trace> read_visual_script_trace() const;

        /**
         * @brief Writes @p value into the property @p name of @c self; false
         *        when there is no such property or @p value is of another
         *        kind.
         */
        bool set_property(std::string_view name, const field_value& value);

        /**
         * @brief What the script hands a save game: the value its
         *        @c on_save(self) hook returns, as JSON text, in @p state
         *        (empty when it defines no @c on_save or returns @c nil),
         *        or, while a restored state waits for its @c on_start
         *        (@ref restore_state), that state, as it was handed over.
         *        False, with @p error set, when the hook fails (which also
         *        stops the behaviour, as any hook's error does) or returns
         *        what has no data form: a save must not report success
         *        without the state.
         */
        bool save_state(std::optional<std::string>& state, std::string& error);

        /**
         * @brief The game data version of the restored state waiting for the
         *        script's @c on_start, which @ref save_state hands over in
         *        place of @c on_save's; @c std::nullopt when none waits.
         */
        std::optional<std::int64_t> pending_game_version() const noexcept;

        /**
         * @brief Hands the script the state @ref save_state gave, @p state
         *        (JSON text), through its @c on_load(self, state,
         *        game_version) hook, once its @c on_start has run
         *        (@ref after_start), so the state is not reset by the start.
         *        Until then the state waits as it is: a save taken
         *        meanwhile holds it, and a later restore replaces it.
         */
        void restore_state(std::string state, std::int64_t game_version);

        /**
         * @brief Runs @p action at once when the script's @c on_start has
         *        run, otherwise right after it: how a save game's restored
         *        properties and state outlast the start.
         */
        void after_start(std::function<void()> action);

        void on_enable() override;
        void on_start() override;
        void on_fixed_update(double delta_time) override;
        void on_update(double delta_time) override;
        void on_disable() override;
        void on_destroy() override;

    private:
        // The host re-binds a behaviour on a hot reload and detaches it on
        // shutdown.
        friend struct script_host::state;

        // Calls the hook @p hook of the script (with @p delta_time when non-
        // null) if this behaviour is running one; an error stops it.
        void call(const char* hook, const double* delta_time = nullptr);

        // Runs the script's on_start if it has not run yet; false when the
        // behaviour cannot be updated (no script, stopped).
        bool ensure_started();

        // Ends the current script (on_disable / on_destroy when attached)
        // and forgets it.
        void release_script(bool end_hooks);

        std::string m_script;
        // The host the scripts load on; null for a behaviour made without one.
        script_host* m_host{nullptr};
        std::unique_ptr<instance> m_instance;
    };

    /**
     * @brief Registers @ref lua_behavior with @p registry as
     *        @c "lua_behavior", with its script and the script's properties
     *        as fields.
     *
     * Called once, by @ref default_type_registry when it is first used.
     */
    ALPHA_API void register_lua_behavior(type_registry& registry);
} // namespace runtime
