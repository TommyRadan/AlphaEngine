-- SPDX-License-Identifier: MIT
-- Copyright (c) 2015-2026 Tomislav Radanovic

---@meta
-- The engine API a script sees, as Lua language server annotations, for
-- editor autocompletion and type checks: the repository's .luarc.json points
-- the Lua language server at it, for every script opened in the
-- repository. Declarations only; the engine never runs this file.
-- runtime/scripting/lua_behavior.hpp describes the API in full, and the
-- unit tests check that this file names every global table function the
-- host binds and that every function it declares exists.

-------------------------------------------------------------------------------
-- Math values. Values, not references: node.position.x = 1 changes a copy.
-------------------------------------------------------------------------------

---@class vec2
---@field x number
---@field y number
---@operator add(vec2|number): vec2
---@operator sub(vec2|number): vec2
---@operator mul(vec2|number): vec2
---@operator div(vec2|number): vec2
---@operator unm: vec2
---@overload fun(x: number, y: number): vec2
---@overload fun(s: number): vec2
---@overload fun(): vec2
vec2 = {}
---@return vec2
function vec2.new(...) end
---@param a vec2
---@param b vec2
---@return number
function vec2.dot(a, b) end
---@param v vec2
---@return number
function vec2.length(v) end
---@param v vec2
---@return vec2
function vec2.normalize(v) end
---@param a vec2
---@param b vec2
---@return number
function vec2.distance(a, b) end
---@param a vec2
---@param b vec2
---@param t number
---@return vec2
function vec2.lerp(a, b, t) end

---@class vec3
---@field x number
---@field y number
---@field z number
---@operator add(vec3|number): vec3
---@operator sub(vec3|number): vec3
---@operator mul(vec3|number): vec3
---@operator div(vec3|number): vec3
---@operator unm: vec3
---@overload fun(x: number, y: number, z: number): vec3
---@overload fun(s: number): vec3
---@overload fun(): vec3
vec3 = {}
---@return vec3
function vec3.new(...) end
---@param a vec3
---@param b vec3
---@return number
function vec3.dot(a, b) end
---@param a vec3
---@param b vec3
---@return vec3
function vec3.cross(a, b) end
---@param v vec3
---@return number
function vec3.length(v) end
---@param v vec3
---@return vec3
function vec3.normalize(v) end
---@param a vec3
---@param b vec3
---@return number
function vec3.distance(a, b) end
---@param a vec3
---@param b vec3
---@param t number
---@return vec3
function vec3.lerp(a, b, t) end
---@return vec3
function vec3.world_up() end
---@return vec3
function vec3.world_forward() end
---@return vec3
function vec3.world_right() end

---@class vec4
---@field x number
---@field y number
---@field z number
---@field w number
---@operator add(vec4|number): vec4
---@operator sub(vec4|number): vec4
---@operator mul(vec4|number|mat4): vec4
---@operator div(vec4|number): vec4
---@operator unm: vec4
---@overload fun(x: number, y: number, z: number, w: number): vec4
---@overload fun(xyz: vec3, w: number): vec4
---@overload fun(s: number): vec4
---@overload fun(): vec4
vec4 = {}
---@return vec4
function vec4.new(...) end
---@param a vec4
---@param b vec4
---@return number
function vec4.dot(a, b) end
---@param v vec4
---@return number
function vec4.length(v) end
---@param v vec4
---@return vec4
function vec4.normalize(v) end
---@param a vec4
---@param b vec4
---@return number
function vec4.distance(a, b) end
---@param a vec4
---@param b vec4
---@param t number
---@return vec4
function vec4.lerp(a, b, t) end

---@class quat
---@field w number
---@field x number
---@field y number
---@field z number
---@operator mul(quat): quat
---@operator mul(vec3): vec3
---@operator mul(number): quat
---@operator add(quat): quat
---@operator sub(quat): quat
---@operator unm: quat
---@overload fun(w: number, x: number, y: number, z: number): quat
---@overload fun(): quat
quat = {}
---@return quat
function quat.new(...) end
---@param euler_radians vec3
---@return quat
function quat.from_euler(euler_radians) end
---@param direction vec3
---@param up? vec3
---@return quat
function quat.look_at(direction, up) end
---@param x vec3
---@param y vec3
---@param z vec3
---@return quat
function quat.from_basis(x, y, z) end
---@param a quat
---@param b quat
---@param t number
---@return quat
function quat.slerp(a, b, t) end
---@param a quat
---@param b quat
---@param t number
---@return quat
function quat.nlerp(a, b, t) end
---@param q quat
---@return vec3
function quat.euler(q) end
---@param q quat
---@return quat
function quat.normalize(q) end
---@param q quat
---@return quat
function quat.inverse(q) end
---@param a quat
---@param b quat
---@return number
function quat.dot(a, b) end
---@param q quat
---@return mat4
function quat.to_mat4(q) end

---@class mat4
---@operator mul(mat4): mat4
---@operator mul(vec4): vec4
---@overload fun(diagonal?: number): mat4
mat4 = {}
---@return mat4
function mat4.new(...) end
---@param m mat4
---@param column integer 1-based
---@param row integer 1-based
---@return number
function mat4.get(m, column, row) end
---@param m mat4
---@param column integer 1-based
---@param row integer 1-based
---@param value number
function mat4.set(m, column, row, value) end
---@return mat4
function mat4.translate(...) end
---@return mat4
function mat4.rotate(...) end
---@return mat4
function mat4.scale(...) end
---@param eye vec3
---@param target vec3
---@param up vec3
---@return mat4
function mat4.look_at(eye, target, up) end
---@param fov_y number radians
---@param aspect number
---@param near number
---@param far number
---@return mat4
function mat4.perspective(fov_y, aspect, near, far) end
---@return mat4
function mat4.ortho(left, right, bottom, top, near, far) end
---@param m mat4
---@return mat4
function mat4.inverse(m) end
---@param m mat4
---@return mat4
function mat4.transpose(m) end

-------------------------------------------------------------------------------
-- Nodes, scenes and components. Handles: a destroyed node reports valid()
-- false, and any other use of it raises an error.
-------------------------------------------------------------------------------

---@class node
---@field name string
---@field active boolean Changing it from a hook applies after the stage.
---@field active_in_hierarchy boolean read only
---@field destroy_pending boolean read only
---@field position vec3 local
---@field rotation quat local
---@field euler vec3 local, radians
---@field scale vec3 local
---@field world_position vec3
---@field world_matrix mat4 read only
---@field forward vec3 read only
---@field right vec3 read only
---@field up vec3 read only
---@field parent node? nil for the scene root; changing it from a hook applies after the stage
local node = {}
---@return boolean
function node:valid() end
---@param target vec3
---@param up? vec3
function node:look_at(target, up) end
---@return node[]
function node:children() end
---@param name string
---@return node?
function node:find(name) end
---@return scene?
function node:scene() end
---@return light?
function node:light() end
---@return camera?
function node:camera() end
---@return decal?
function node:decal() end
---@return terrain?
function node:terrain() end
---@return volume?
function node:volume() end
---@return fluid?
function node:fluid() end
---@return hair?
function node:hair() end
--- The node's particle effect, the handle get_component("particles") gives.
---@return particles?
function node:particles() end
---@return foliage?
function node:foliage() end
---@return water?
function node:water() end
---@return reflection_probe?
function node:reflection_probe() end
---@return irradiance_volume?
function node:irradiance_volume() end
---@return rigidbody?
function node:rigidbody() end
---@return character_controller?
function node:character_controller() end
---@return joint?
function node:joint() end
---@return ragdoll?
function node:ragdoll() end
---@return soft_body?
function node:soft_body() end
---@return destructible?
function node:destructible() end
---@return buoyancy?
function node:buoyancy() end
---@return audio_source?
function node:audio_source() end
--- The node's audio middleware event (an "audio_event" component), or nil.
---@return audio_event?
function node:audio_event() end
--- The node's pawn component, which a player possesses (gameplay), or nil.
---@return pawn?
function node:pawn() end
--- The node's spawn point component, or nil.
---@return component?
function node:spawn_point() end
--- The self of the node's first scripted behaviour, or of the first running the script at path.
---@param path? string
---@return table?
function node:script(path) end
---@return table[]
function node:scripts() end
--- Attaches the script at the VFS path after the node's other behaviours and returns its self.
---@param path string
---@param properties? table declared properties to set before it starts
---@return table
function node:add_script(path, properties) end
--- Adds a component of a registered type ("light", "camera", "decal", "particles", "mesh", "rigidbody",
--- "collider", "character_controller", "joint", "vehicle", ...).
---@param type string
---@param fields? table registered fields to set before it attaches
---@return component
function node:add_component(type, fields) end
---@param type string
---@return component?
function node:get_component(type) end
---@param type string
---@return boolean
function node:has_component(type) end
--- Deferred from a hook; false when the node had none.
---@param type string
---@return boolean
function node:remove_component(type) end
---@return string[]
function node:components() end
---@param props? panel_props
---@return widget
function node:add_panel(props) end
---@param props label_props
---@return widget
function node:add_label(props) end
---@return widget?
function node:ui() end
--- Builds a UI document's widgets as nodes under this one, one per widget, named as the widgets are.
---@param path string the VFS path of a .ui.json file
---@param options? { font: string? } font: the font of a label the document gives none
---@return ui_document
function node:load_ui(path, options) end
--- The world panel on the node: a UI document drawn into a texture and shown on a quad; nil without one.
---@return ui_panel?
function node:ui_panel() end
--- The UI document shown on the screen at the node's place in the world (a nameplate, a marker); nil without one.
---@return ui_anchor?
function node:ui_anchor() end
--- The material the node's mesh draws with, when the mesh shares its ownership (a mesh a scene file or a
--- script gave a material); it may be shared with other meshes built from the same description.
---@return material?
function node:material() end

---@class lines_props
---@field positions vec3[] two or more
---@field colors? vec3[] one per position
---@field mode? "strip"|"segments" "strip" by default; "segments" draws a line per pair
---@field material material a "line" material

---@class points_props
---@field positions vec3[]
---@field colors? vec3[] one per position
---@field material material a "points" material

--- From a hook: spawns the model under the node once it has loaded, then calls on_spawned with its bounds.
---@param model asset a model (assets.model)
---@param on_spawned? fun(min: vec3?, max: vec3?)
function node:add_model(model, on_spawned) end

---@class instances_props
---@field mesh asset a mesh (assets.mesh)
---@field count integer
---@field material material an "instanced" material, or a "standard" one with set("instanced", true)

--- Many copies of one mesh in one instanced draw; instances run from 1 to count.
---@class instances
---@field count integer read only
local instances = {}
--- The world-space transform of instance i; the node's pose does not move the instances.
---@param i integer
---@param transform mat4
function instances:set_transform(i, transform) end
---@param i integer
---@param color vec3|vec4
function instances:set_color(i, color) end
--- The world-space transforms of instances first, first + 1, ... (first is 1 by default), in one call: a flat
--- list of 16 numbers per instance, each mat4 column by column (the order of mat4:get's columns and rows), or
--- a list of mat4s. Far cheaper than set_transform per instance; a list that runs past count is an error.
---@param transforms number[]|mat4[]
---@param first? integer
function instances:set_transforms(transforms, first) end
--- The tints of instances first, first + 1, ... (first is 1 by default), in one call: a flat list of 4 numbers
--- per instance (red, green, blue, alpha), or a list of vec3s or vec4s.
---@param colors number[]|vec3[]|vec4[]
---@param first? integer
function instances:set_colors(colors, first) end

--- Gives the node count copies of a mesh in one instanced draw; it keeps the material alive.
---@param props instances_props
---@return instances
function node:add_instances(props) end
--- The instances the node draws (node:add_instances), or nil when it draws none.
---@return instances?
function node:instances() end

--- Gives the node a line, drawn at its pose; it keeps the material alive.
---@param props lines_props
function node:add_lines(props) end
--- Gives the node a point cloud, drawn at its pose; it keeps the material alive.
---@param props points_props
function node:add_points(props) end

---@class scene
---@field root node read only
---@field name string read only: the name the scene manager loaded it under
---@field source string? read only: the VFS path of the file it was loaded from
---@field enabled boolean
local scene = {}
---@return boolean
function scene:valid() end
---@param name? string
---@param parent? node
---@return node
function scene:create_node(name, parent) end
--- Deferred until the scene's next drain.
---@param target node
function scene:destroy_node(target) end
---@param name string
---@return node?
function scene:find(name) end
--- Bakes the scene's lightmaps and irradiance volumes now on the GPU and gives them to its static, lightmapped
--- meshes and its volumes.
--- options: directory (under the content root, "lightmaps"), name (the file stem), resolution (512, at most
--- graphics.lightmap_page_size), texels_per_unit (16), samples (256), samples_per_pass (16, at most 64), bounces (2),
--- seed (1); each a number of its kind within its bounds, else nothing is baked. It blocks the frame until it is done,
--- logging its progress; the next frame's step is clamped to the clock's max_delta_time (a quarter second by default).
---@param options? table
---@return string[]? written the lightmaps written, then the irradiance volumes, as the content root names them
---@return string? error why nothing was baked
function scene:bake_lighting(options) end

--- A component by its registered type: reads and writes the type's registered fields by name.
---@class component
---@field type string read only
---@field node node read only
---@field [string] any
local component = {}
---@return boolean
function component:valid() end
-- A mesh component also has morph_target_count(), morph_target(name), morph_weight(target) and
-- set_morph_weight(target, weight); an animator set_graph(path), has_graph(), set_float(name, v),
-- set_int(name, v), set_bool(name, v), set_trigger(name), reset_trigger(name), parameter(name),
-- set_rig(path), set_rig_input(name, value),
-- state(layer), set_state(name, layer, fade, blend), inertialize(duration), set_desired_velocity(v, facing),
-- set_trajectory(points), layer_weight(layer), set_layer_weight(layer, w),
-- set_root_motion(target, mode), root_motion(), set_ik_target(name, target, weight, rotation), retarget(model, options),
-- clip_names(), set_update_lod(on), update_lod(), update_interval() and update_count(); a rigidbody
-- add_force(f), add_force_at(f, p), add_torque(t), add_impulse(i), add_impulse_at(i, p),
-- add_angular_impulse(i), wake_up() and is_sleeping(); a
-- character controller move(v), jump(speed), set_velocity(v), velocity() and is_grounded(); a joint
-- position() and is_simulated(); a vehicle set_input(throttle, steering, brake, handbrake) (brake
-- and handbrake 0 when left out), set_throttle(v), set_steering(v), set_brake(v), set_handbrake(v),
-- set_gear(n), input(), is_simulated(), forward_speed(), engine_rpm(), gear(), wheel_count(),
-- wheels_in_contact() and wheel(i) (a vehicle_wheel); a navigation agent set_destination(v), stop(), destination() (nil
-- without one), arrived(), velocity(), on_mesh(), on_unloaded_ground(), set_filter(f) (a navigation_filter, nil for the default),
-- filter(), set_flying(on) and flying(); a behaviour tree blackboard(), status(),
-- active_path(), scores() (each named utility option's last score, by name) and halt(); a state tree blackboard(), state() (the active leaf state's name, nil
-- when none is), in_state(name), state_time(), active_path(), send_event(name) and stop(); a perception component target(), sees(node), visible(), last_seen(),
-- heard(), heard_source() and forget(); an audio source play(), stop() and is_playing(); an audio
-- event play(), stop(), is_playing() and set_parameter(name, value); a sequence
-- player play(), pause(), stop(), seek(time), time(), length() and is_playing(); a GPU-animated crowd
-- ("animated_instances", instances numbered from 1) add(position, clip, speed, time, loop, yaw), velocity(clip),
-- set_placement(i, position, yaw, scale), position(i), play(i, clip, fade, time, loop), set_speed(i, speed),
-- speed(i), time(i), clip(i), count(), clear(), is_handed(i) and character(i); a particle effect
-- the methods of particles below.

--- One wheel of a vehicle as of the last physics step (a vehicle's wheel(i): 2i - 1 is axle i's left
--- wheel, 2i its right one).
---@class vehicle_wheel
---@field contact boolean whether it touches the ground
---@field contact_point vec3? where it touches, in world space
---@field contact_node node? the node it stands on
---@field suspension_length number metres from its suspension's attachment to its centre
---@field steer_angle number degrees, positive to the left
---@field rotation number degrees about its axle
---@field spin number degrees per second, positive rolling forward

--- A behaviour tree's blackboard (a behaviour tree component's blackboard(), a Lua leaf's ctx.blackboard).
---@class blackboard
local blackboard = {}
---@param key string
---@return boolean|number|string|vec3|node|nil
function blackboard:get(key) end
--- Sets a key; nil erases it.
---@param key string
---@param value boolean|number|string|vec3|node|nil
function blackboard:set(key, value) end
---@param key string
---@return boolean
function blackboard:has(key) end
--- Erases a key; with no key, every key.
---@param key string?
function blackboard:clear(key) end
---@return string[]
function blackboard:keys() end

--- A particle effect playing from its node (+Z its emitters' up).
---@class particles: component
---@field effect string the .particles.json path; assigning loads it, "" clears it
---@field auto_play boolean plays as it attaches
---@field max_particles integer the effect's budget, shared by its emitters; 0 their own
---@field seed integer
local particles = {}
--- Starts every emitter from the beginning; live particles carry on.
function particles:play() end
--- Stops spawning; live particles die out.
function particles:stop() end
--- Kills every live particle.
function particles:clear() end
---@return boolean
function particles:is_playing() end
--- Whether it still spawns or a particle it spawned may still live.
---@return boolean
function particles:is_alive() end
--- Sets an effect parameter by name: a number, a vec3 (a vector) or a vec4 (a colour), as the effect declares it;
--- an error for a name the effect lacks or a value of another kind.
---@param name string
---@param value number|vec3|vec4
function particles:set_parameter(name, value) end
---@param name string
---@return number|vec3|vec4|nil
function particles:parameter(name) end
--- Sets every parameter back to the effect's defaults.
function particles:reset_parameters() end

--- A mesh component's morph targets (blend shapes), each named by its 1-based index or its name.
---@class mesh: component
local mesh = {}
---@return integer
function mesh:morph_target_count() end
--- The index of the first target named name, or nil.
---@param name string
---@return integer?
function mesh:morph_target(name) end
---@param target integer|string
---@return number
function mesh:morph_weight(target) end
--- Sets one target's weight (1 adds the whole target); an error for a target the mesh lacks.
---@param target integer|string
---@param weight number
function mesh:set_morph_weight(target, weight) end

--- An animator's animation graph and its parameters. A layer is named by its 1-based index or its
--- name, the first when nil; a parameter or layer the graph lacks, or a call with no graph set, is an error.
---@class animator: component
local animator = {}
--- Plays the animation graph asset (a .animgraph.json file, named by its path or its GUID) over the
--- animator's skeleton and clips, from its entry states; nil goes back to the clips. An error when it
--- cannot be read or played.
---@param path string?
function animator:set_graph(path) end
---@return boolean
function animator:has_graph() end
--- Gives the animator a face: the expressions of the face asset (a .face.json file, named by its path or
--- its GUID), blended over the morph targets and the jaw and eyes the model's face rig maps; nil takes it
--- away. An error when it cannot be read.
---@param path string?
function animator:set_face(path) end
--- Eases the face's expression to weight (0 to 1) over seconds (at once without). An error without a face
--- or for an expression it lacks.
---@param name string
---@param weight number
---@param seconds number?
function animator:set_expression(name, weight, seconds) end
--- The expression's weight now; 0 for one the face lacks.
---@param name string
---@return number
function animator:expression(name) end
--- The weight the face's expressions and its lip sync give a shape of the face rig, by ARKit's name
--- ("jawOpen"); an error for a name the rig lacks.
---@param name string
---@return number
function animator:face_shape(name) end
--- Moves the face's mouth with the viseme track (a .visemes.json file) at the path, from its start, by the
--- animator's own clock; a dialogue line said from the animator's node does this by itself, following its
--- voice. An error when the track cannot be read.
---@param path string
function animator:play_line(path) end
--- Ends the line playing on the face; the mouth eases back to rest.
function animator:stop_line() end
--- Whether a line plays on the face.
---@return boolean
function animator:speaking() end
--- A viseme's weight on the face now, by its name (sil, PP, FF, TH, DD, kk, CH, SS, nn, RR, aa, E, ih, oh,
--- ou); an error for another name.
---@param name string
---@return number
function animator:viseme(name) end
---@param name string
---@param value number
function animator:set_float(name, value) end
--- Sets an int parameter, rounded.
---@param name string
---@param value integer
function animator:set_int(name, value) end
---@param name string
---@param value boolean
function animator:set_bool(name, value) end
--- Sets a trigger, which stays set until a transition consumes it.
---@param name string
function animator:set_trigger(name) end
---@param name string
function animator:reset_trigger(name) end
--- A parameter's value: a boolean for a bool or trigger, else a number.
---@param name string
---@return number|boolean
function animator:parameter(name) end
--- The name of the state the layer entered last.
---@param layer integer|string?
---@return string
function animator:state(layer) end
--- Enters a state of the layer directly, cross-fading ("cross_fade", the default) or inertializing
--- ("inertialize") over fade seconds (none snaps).
---@param name string
---@param layer integer|string?
---@param fade number?
---@param blend "cross_fade"|"inertialize"|nil
function animator:set_state(name, layer, fade, blend) end
--- Runs a rig graph (a .rig.json asset, by path or GUID) over the pose the animation graph evaluates to; nil
--- takes it off. An error when it cannot be read or the animator has no skeleton.
---@param path string?
function animator:set_rig(path) end
--- Sets an input of the rig graph: a number for a scalar input, a vec3 for a vector input (in the model's
--- space) or a point input (a world position). An error without a rig or such an input.
---@param name string
---@param value number|vec3
function animator:set_rig_input(name, value) end
--- Decays the pose from what showed to what the graph plays over duration seconds (0 snaps).
---@param duration number
function animator:inertialize(duration) end
--- Asks the graph's motion matching to move at the world velocity v (m/s), facing the way facing points or,
--- without it, the way it moves; nil stops asking, and the frames carry on their own trajectories.
---@param velocity vec3?
---@param facing vec3?
function animator:set_desired_velocity(velocity, facing) end
--- Asks the graph's motion matching to follow these world places and facings, seconds from now, in place of
--- the trajectory the desired velocity predicts; nil or an empty list clears it.
---@param points { time: number, position: vec3, facing: vec3 }[]?
function animator:set_trajectory(points) end
---@param layer integer|string?
---@return number
function animator:layer_weight(layer) end
--- Sets the layer's weight, 0 to 1.
---@param layer integer|string?
---@param weight number
function animator:set_layer_weight(layer, weight) end
--- Hands the graph's root motion to target (the node the model hangs under) each fixed step: moving
--- its transform ("transform", the default) or walking its character controller ("character_controller");
--- nil stops.
---@param target node?
---@param mode "transform"|"character_controller"|"none"?
function animator:set_root_motion(target, mode) end
--- Aims the graph's IK solver at a world position or a node, reached by weight (1 by default); nil
--- turns it off (a foot-placement solver goes back to the ground). A full-body effector also turns its
--- joint to the world rotation, when given.
---@param name string
---@param target vec3|node?
---@param weight number?
---@param rotation quat?
function animator:set_ik_target(name, target, weight, rotation) end
--- The latest step's root motion in the target's local frame: how far it moved and turned.
---@return vec3 translation
---@return quat rotation
function animator:root_motion() end
--- Plays the clips of model (another character's clip library) on this animator's skeleton: retargets
--- each through both models' humanoid rigs (each meta's animation.humanoid) and adds them under their
--- own names, for a graph set afterwards to play. False while the model is still loading (call again);
--- an error when it failed to load or either rig lacks a bone retargeting needs. plant_feet (true by
--- default) turns the legs so the feet go where the source's go, scaled to the character.
---@param model asset a model (assets.model)
---@param options? { plant_feet: boolean? }
---@return boolean added
function animator:retarget(model, options) end
--- The names of the animator's clips, its own first and then any it retargeted.
---@return string[]
function animator:clip_names() end
--- Overrides the engine's animation update LOD (the animation.update_lod setting) for this animator:
--- true updates it less often with distance and while unseen, false every fixed step, nil follows the
--- setting.
---@param enabled boolean?
function animator:set_update_lod(enabled) end
--- The override set_update_lod set; nil when the animator follows the setting.
---@return boolean?
function animator:update_lod() end
--- Every how many fixed steps the animator advances, as the latest step chose it (1: every step).
---@return integer
function animator:update_interval() end
--- How many times the animator has advanced: the evaluations of its clips or graph.
---@return integer
function animator:update_count() end

---@class light
---@field kind "ambient"|"directional"|"point"|"spot"|"rect"|"disc"|"tube" read only
---@field color vec3 for an area light (rect, disc, tube), the radiance of its surface
---@field intensity number
---@field cast_shadow boolean directional, point, spot and the area lights
---@field range number point, spot and the area lights, measured from an area light's centre
---@field inner_angle number spot, radians
---@field outer_angle number spot, radians
---@field width number rect, along its node's +Y
---@field height number rect, along its node's +Z
---@field radius number disc and tube
---@field length number tube, along its node's +Y, between its caps' centres
---@field two_sided boolean rect and disc: emits from both faces
---@field ies_profile string point and spot: the path of the IES profile shaping it ("" for none), its nadir along its node's +X
---@field light_function string spot, point and directional: the path of the light function graph its colour is multiplied by ("" for none)
---@field light_function_size number directional: the metres of its plane one tile of its light function covers

--- A projected box decal: it projects along its node's forward (+X), its image in the node's Y-Z plane.
---@class decal
---@field size vec3 the box's depth (x), width (y) and height (z)
---@field color vec4 tint of the albedo map; alpha is the opacity
---@field albedo_strength number 0 to 1
---@field normal_strength number 0 to 1, with a normal map
---@field surface_strength number 0 to 1, for roughness and metalness
---@field roughness number
---@field metalness number
---@field sort_order integer higher blends over lower
---@field angle_fade_start number degrees
---@field angle_fade_end number degrees
---@field fade_distance_start number
---@field fade_distance_end number 0 never fades
---@field enabled boolean
---@field albedo_map string path; assigning loads it, "" clears it
---@field normal_map string path; assigning loads it, "" clears it
---@field surface_map string path (glTF ORM: G roughness, B metalness); assigning loads it

--- A grid fluid, smoke and fire simulated on the GPU in a box of cells standing on its node.
---@class fluid
---@field playing boolean whether the simulation runs
---@field steps number the steps run since it was made or last reset (read only)
---@field enabled boolean
---@field density_scale number extinction per world unit at a density of 1
---@field albedo vec3 the share of the extinguished light the smoke scatters, per channel
---@field emission_strength number light emitted per world unit at 1500 K; 0 emits nothing
---@field buoyancy number upward acceleration per kelvin of heat
---@field vorticity number vorticity confinement's strength
---@field cooling number the exponential rate heat is lost at, per second
local fluid = {}
--- Starts or resumes the simulation.
function fluid:play() end
--- Holds the simulation where it is.
function fluid:pause() end
--- Clears the grid to rest, empty, before its next step.
function fluid:reset() end
--- The density and temperature rates of a source, numbered 1 to 4.
---@param index integer
---@return number density_rate
---@return number temperature_rate
function fluid:source_rates(index) end
--- Sets the density and temperature rates of a source, numbered 1 to 4.
---@param index integer
---@param density_rate number
---@param temperature_rate number
function fluid:set_source_rates(index, density_rate, temperature_rate) end

--- Strand hair or fur growing at its node, simulated on the GPU.
---@class hair
---@field playing boolean whether the simulation runs
---@field steps number the steps run since it was made or last reset (read only)
---@field strands number the render strands (read only)
---@field guides number the guides simulated (read only)
---@field enabled boolean
---@field wind vec3 an acceleration every free point takes, in the world
---@field gravity vec3 metres per second squared, in the world
---@field damping number the share of a point's velocity lost each step
---@field root_stiffness number the pull toward the rest shape at the root
---@field tip_stiffness number the pull toward the rest shape at the tip
---@field color vec3 the fibres' colour in linear light
---@field roughness number the fibres' longitudinal roughness, from 0.15 to 1
local hair = {}
--- Starts or resumes the simulation.
function hair:play() end
--- Holds the simulation where it is.
function hair:pause() end
--- Puts the hair back at rest before its next step.
function hair:reset() end

--- A sparse volume: a NanoVDB file's density grid, and temperature grid where it has one, placed by its node
--- and marched by the volumetric fog pass.
---@class volume
---@field volume string path of the .nvdb file; assigning loads it, "" clears it
---@field density_scale number extinction per world unit at a density of 1
---@field albedo vec3 the share of the extinguished light the medium scatters, per channel
---@field emission_strength number light emitted per world unit at 1500 K; 0 emits nothing
---@field temperature_scale number kelvin per temperature value
---@field temperature_offset number kelvin at a temperature value of 0
---@field enabled boolean

--- A heightmap terrain centred on its node, rising along its +Z, drawn in tiles finer near the camera.
---@class terrain
---@field size number side in metres
---@field height_scale number height of the heightmap's top above its bottom, in metres
---@field lod_distance number how near, in tile sides, a tile comes to the camera before it splits
---@field casts_shadow boolean
---@field heightmap string GUID or path of the .heightmap.png / .r16 it reads; assigning reads it, "" clears it
---@field splat_map string GUID or path of the .splatmap.png it blends its layers by; assigning reads it
---@field resolution integer the heightmap's samples along each side (read only)
---@field has_holes boolean whether the splat map has a texel whose four weights are all 0 (read only)
---@field tile_count integer the tiles drawn last frame (read only)
local terrain = {}
--- The surface's height in the world under the world point (x, y).
---@param x number
---@param y number
---@return number? height nil off the terrain or in a hole
function terrain:height_at(x, y) end
--- The surface's unit normal in the world under the world point (x, y).
---@param x number
---@param y number
---@return vec3
function terrain:normal_at(x, y) end

--- A foliage layer: plants of a few types in its node's space, drawn at the level of detail their distance calls
--- for and swaying in the wind.
---@class foliage
---@field layer string GUID or path of the .foliage.json description it draws; assigning reads it, "" clears it
---@field instances string GUID or path of the .foliage file of its plants; assigning reads it, "" scatters them
---@field instance_count integer the plants (read only)
---@field wind_direction vec2 the way the wind blows, in the world's XY plane, while the scene has none (the wind table)
---@field wind_strength number how far, in metres, the wind leans a plant's top; the scene's, at 5 metres per second
---@field wind_frequency number the sways a second
local foliage = {}
--- Scatters the description's rules again, over the node's terrain or the description's area.
---@return integer placed the plants it placed
function foliage:scatter() end
--- Paints plants of a type over a disc of the node's space: the type's plants within it replaced by those its rule
--- places over the ground there (the same plants each time a spot is painted).
---@param x number the disc's centre along the node's X
---@param y number the disc's centre along the node's Y
---@param radius number the disc's radius, in metres
---@param type string the name of the type of plant
---@return integer placed the plants it placed
function foliage:paint(x, y, radius, type) end
--- Removes the plants within a disc of the node's space.
---@param x number the disc's centre along the node's X
---@param y number the disc's centre along the node's Y
---@param radius number the disc's radius, in metres
---@param type? string the name of the only type of plant to remove; every type when absent
---@return integer removed the plants it removed
function foliage:erase(x, y, radius, type) end
--- Writes the plants to the .foliage file they are saved by (its `instances`); an error when it cannot.
function foliage:save() end
--- What the last frame drew.
---@return foliage_stats
function foliage:stats() end

---@class foliage_stats
---@field instances integer the layer's plants
---@field cells_drawn integer the cells within their types' draw distance
---@field cells_culled integer the cells past it
---@field instances_drawn integer the plants of the cells drawn, before the GPU culls them one by one
---@field instances_culled integer the plants of the cells culled
---@field draws integer the instanced draws, one per cell drawn

--- A water surface: a lake, a rectangle centred on its node, or an ocean to the horizon at its node's height, moved
--- by up to four Gerstner waves.
---@class water
---@field body string "lake" or "ocean"
---@field size vec2 a lake's sides in metres, in its node's X and Y
---@field cell_size number the spacing of the grid it is drawn on, in metres
---@field color vec4 the colour its body scatters back (rgb) and how much it hides, seen straight on, where the scene behind it is not known (a)
---@field roughness number
---@field absorption vec3 what a metre of it absorbs of each colour of what lies behind it
---@field refraction number how far its waves shift what is seen through it, a share of the picture's height
---@field foam_width number the water's depth, in metres, below which foam shows along a shore (0 for none)
---@field foam_strength number how white the foam is where the water is shallowest (0-1)
---@field density number kilograms per cubic metre, which what floats in it displaces
local water = {}
--- The 1-based wave's direction (degrees from +X towards +Y), wavelength and amplitude (metres) and steepness (0-1).
---@param index integer 1 to 4
---@return number direction, number wavelength, number amplitude, number steepness
function water:wave(index) end
--- Sets the 1-based wave; an amplitude of 0 turns it off.
---@param index integer 1 to 4
---@param direction number degrees from +X towards +Y
---@param wavelength number metres between crests
---@param amplitude number metres the crests rise above the still surface
---@param steepness number 0 (a sine) to 1 (a trochoid)
function water:set_wave(index, direction, wavelength, amplitude, steepness) end
--- The surface's height in the world over the world point (x, y), now.
---@param x number
---@param y number
---@return number? height nil off a lake
function water:height_at(x, y) end
--- The surface's unit normal over the world point (x, y), now.
---@param x number
---@param y number
---@return vec3? normal nil off a lake
function water:normal_at(x, y) end

--- A local reflection probe: the scene captured around its node, which the lit materials inside its box reflect.
---@class reflection_probe
---@field size vec3 the box's size along the node's axes
---@field blend_distance number how far inside the box's faces it fades in
---@field intensity number
---@field priority integer higher blends first where boxes overlap
---@field baked_capture string path of a .probe.ktx2 taken in place of capturing; assigning loads it, "" clears it
local reflection_probe = {}
--- Has the probe captured again, as after a change to the scene it reflects.
function reflection_probe:capture() end
--- Writes the probe's current capture to a .probe.ktx2 file.
---@param path string
---@return boolean ok
---@return string? error why it was not written (before the probe is first captured, say)
function reflection_probe:save_capture(path) end

--- A box of baked irradiance probes at its node, which lights what moves through it (scene:bake_lighting bakes it).
---@class irradiance_volume
---@field size vec3 the box the next bake places probes through, along the node's axes
---@field spacing number about how far apart the next bake places the probes
---@field dynamic boolean whether the renderer updates the probes as the scene changes (on a device with ray queries)
---@field baked string path of the .irradiance.ktx2 it lights with; assigning loads it, "" clears it
local irradiance_volume = {}

---@class camera
---@field priority integer
---@field main boolean
---@field enabled boolean
---@field viewport vec4 x, y, width and height, as fractions of the target
---@field target render_texture? what it renders into; nil for the window
---@field field_of_view number perspective only
---@field near_clip number perspective only
---@field far_clip number perspective only
---@field infinite_far boolean perspective only: no far plane, whatever far_clip is (off by default)
---@field depth_of_field boolean perspective only: blur what lies off the focus (off by default)
---@field focus_distance number perspective only: the distance in focus, world units
---@field aperture number perspective only: the f-number (0.7 to 64); smaller blurs more
---@field focal_length number perspective only: millimetres (1 to 2000); longer blurs more
---@field blade_count integer perspective only: the aperture's blades, the bokeh's sides; a disc below 3
---@field blade_rotation number perspective only: the aperture polygon's rotation, radians
---@field lens_flare number the lens flare's brightness, 0 (off) to 16
---@field chromatic_aberration number the red and blue's parting at the corners, a fraction of the height (0 to 0.05; 0 off)
---@field vignette number how much the corners darken, 0 (off) to 1 (black)
---@field film_grain number the film grain's strength, 0 (off) to 1
---@field sharpen number how much the image's detail is sharpened, 0 (off) to 1
local camera = {}
--- A camera cut: the next frame blends in nothing from before it.
function camera:cut() end

---@class rigidbody
---@field mass number
---@field linear_velocity vec3
---@field angular_velocity vec3
---@field sleeping boolean read only
local rigidbody = {}
---@param force vec3
function rigidbody:add_force(force) end
---@param force vec3
---@param point vec3
function rigidbody:add_force_at(force, point) end
---@param torque vec3
function rigidbody:add_torque(torque) end
---@param impulse vec3
function rigidbody:add_impulse(impulse) end
---@param impulse vec3
---@param point vec3
function rigidbody:add_impulse_at(impulse, point) end
---@param impulse vec3
function rigidbody:add_angular_impulse(impulse) end
function rigidbody:wake_up() end

--- Floats its node's dynamic rigidbody on the scene's water: a box around the node stands for the body, and
--- the water under it lifts it and drags it each fixed step.
---@class buoyancy
---@field size vec3 the box's sides in metres, along the node's axes, before its scale
---@field center vec3 the box's centre in the node's own space
---@field drag number the rate, per second, at which the speed of a body wholly under water decays
---@field submerged number read only: the share, 0 to 1, of the box under water at the last fixed step
local buoyancy = {}

---@class character_controller
---@field radius number
---@field height number
---@field max_slope_angle number degrees
---@field step_height number
---@field gravity_scale number
---@field move_velocity vec3 the velocity it walks at; assigning it walks
---@field velocity vec3 what it moved at over the last step; assigning it sets it outright for the next step
---@field grounded boolean read only: on walkable ground
---@field ground_state "on_ground"|"on_steep_ground"|"not_supported"|"in_air" read only
---@field ground_normal vec3 read only
---@field ground_velocity vec3 read only
---@field ground_node node? read only: nil in the air
local character_controller = {}
--- Walks at velocity (its vertical part ignored) from the next step on, until changed.
---@param velocity vec3
function character_controller:move(velocity) end
--- Jumps at speed (m/s, up) at the next step, when it stands on walkable ground.
---@param speed number
function character_controller:jump(speed) end

---@class joint
---@field type "fixed"|"hinge"|"slider"|"distance"|"cone"|"six_dof"
---@field connected node? the node it is tied to directly; assigning nil ties it to the world
---@field connected_name string the name of the node it ties to (the nearest above it); "" for the world
---@field anchor vec3 in the node's local space
---@field axis vec3 in the node's local space
---@field normal vec3 the frame's second axis
---@field auto_connected_anchor boolean
---@field connected_anchor vec3 in the connected node's local space
---@field collide_connected boolean
---@field limits_enabled boolean a hinge's or slider's limits
---@field limit_min number degrees for a hinge, metres for a slider
---@field limit_max number degrees for a hinge, metres for a slider
---@field min_distance number a distance joint's; negative: as made
---@field max_distance number a distance joint's; negative: as made
---@field cone_angle_y number degrees
---@field cone_angle_z number degrees
---@field twist_min number degrees
---@field twist_max number degrees
---@field motor "off"|"velocity"|"position"
---@field motor_target number a hinge's degrees (per second), a slider's metres (per second)
---@field motor_target_rotation quat a cone's or six-DOF joint's
---@field motor_target_angular_velocity vec3 degrees per second, a cone's or six-DOF joint's
---@field motor_target_position vec3 a six-DOF joint's
---@field motor_target_velocity vec3 a six-DOF joint's
---@field motor_max_force number newtons
---@field motor_max_torque number newton metres
---@field simulated boolean read only: in the simulation
---@field position number read only: a hinge's angle, a slider's position, a distance joint's length
---@field rotation quat read only: the node's frame relative to the connected side's
local joint = {}
--- Limits a hinge to min..max degrees, or a slider to min..max metres.
---@param min number
---@param max number
function joint:set_limits(min, max) end
--- Drives the joint (mode "off", "velocity" or "position"), towards or at target when given.
---@param mode "off"|"velocity"|"position"
---@param target? number
function joint:set_motor(mode, target) end

---@class ragdoll
---@field mode "kinematic"|"simulated"|"powered" assigning switches with no blend
---@field pinned boolean powered, the root part stays kinematic on its animated pose
---@field motor_frequency number Hz, how stiffly a powered ragdoll holds the animated pose
---@field motor_damping number 0 bounces, 1 settles without overshoot
---@field motor_max_torque number newton metres, the most a powered motor turns with
---@field layer integer the collision layer of every part, 0..31
---@field simulated boolean read only: its bodies are in the simulation
---@field sleeping boolean read only: every body sleeps
---@field speed number read only: the fastest body's speed, metres per second
---@field blend number read only: how much it poses the model, 1 limp or powered, falling to 0 as it blends back
---@field profile string read only: the profile played, or ""
---@field balance boolean whether it keeps its balance, falling and getting up, while it plays a profile
---@field balance_state "standing"|"fallen"|"getting_up" read only
local ragdoll = {}
--- Plays the ragdoll asset's profile from the next step on, easing to it over blend_seconds; "" drops it.
--- False for a name the asset has no profile of.
---@param name string
---@param blend_seconds? number
---@return boolean
function ragdoll:set_profile(name, blend_seconds) end
--- A hit at point: pushes the part nearest it by impulse and weakens it and its neighbours, which recover.
---@param point vec3
---@param impulse vec3 newton seconds
---@param reaction? {drop: number?, spread: integer?, recovery: number?}
function ragdoll:hit(point, impulse, reaction) end
--- The strength the part on the joint drives with after the last step, or nil without a profile or such a part.
---@param joint string
---@return number?
function ragdoll:part_strength(joint) end
--- How far the body on the joint is from where the animation puts it, in metres, or nil.
---@param joint string
---@return number?
function ragdoll:part_offset(joint) end
--- Switches to mode from the next step on; back to "kinematic", blends to the animation over blend_seconds.
---@param mode "kinematic"|"simulated"|"powered"
---@param blend_seconds? number
function ragdoll:set_mode(mode, blend_seconds) end
--- Stands the model up where the ragdoll lies and blends back to the animation; false when it cannot.
---@param blend_seconds? number
---@return boolean
function ragdoll:recover(blend_seconds) end
--- Pushes the dynamic parts at the next step: all of them by mass, or at point the part nearest it.
---@param impulse vec3 newton seconds
---@param point? vec3
function ragdoll:add_impulse(impulse, point) end
--- Sets every dynamic part's velocity at the next step.
---@param velocity vec3
function ragdoll:set_velocity(velocity) end
--- Where the body on the joint named joint is after the last step, or nil.
---@param joint string
---@return vec3?
function ragdoll:part_position(joint) end

---@class destructible
---@field break_impulse number newton seconds, the contact impulse that breaks it; 0 breaks only when asked
---@field density number kilograms per cubic metre of its pieces
---@field debris_lifetime number seconds of game time each piece lasts
---@field burst_speed number metres per second the pieces fly out from the blow
---@field broken boolean read only: it broke, or a break was asked for
---@field pieces integer read only: how many pieces its fracture has
local destructible = {}
--- Breaks it at the next fixed step, as a blow of impulse at the world point; false when it cannot.
---@param point vec3
---@param impulse? vec3 newton seconds
---@return boolean
function destructible:break_at(point, impulse) end
--- Makes it whole again; the pieces of its last break stay until their time is up.
function destructible:restore() end

---@class soft_body
---@field pin "none"|"min_x"|"max_x"|"min_y"|"max_y"|"min_z"|"max_z" the side of the mesh pinned to the node
---@field wind vec3 metres per second, world space, blowing besides the scene's wind
---@field wind_share number how much of the scene's wind (the wind table) blows on it, 1 by default; 0 for none
---@field wind_drag number how hard the wind pushes
---@field wind_turbulence number 0 steady to 1 gusting from calm to twice as strong
---@field pressure number the gas inside a closed mesh, 0 for none
---@field gravity_factor number
---@field linear_damping number
---@field skin_joint string the joint of the animator on the node or above it that the body follows; "" for none
---@field skin_max_distance number metres the side furthest from the pinned one swings from where the joint carries it
---@field skinned boolean read only: bound to its joint and following it
---@field simulated boolean read only: the body is in the simulation
---@field sleeping boolean read only
---@field particle_count integer read only
local soft_body = {}
--- Adds velocity to every particle that is not pinned at the next step.
---@param velocity vec3 metres per second
function soft_body:add_velocity(velocity) end
--- Wakes the body at the next step.
function soft_body:wake() end
--- Builds the body again, at rest at the node, at the next step.
function soft_body:rebuild() end
--- Particle index's (from 1) world position after the last step, or nil.
---@param index integer
---@return vec3?
function soft_body:particle_position(index) end

---@class graph_voice
---@field playing boolean read only: whether the graph still plays
local graph_voice = {}
function graph_voice:stop() end
--- Sets the graph's parameter name, ramped across the next block; an error for a name it has none of.
---@param name string
---@param value number
function graph_voice:set_parameter(name, value) end
--- Fires the graph's trigger name; an error for a name it has none of.
---@param name string
function graph_voice:trigger(name) end
---@param position vec3
function graph_voice:set_position(position) end
---@param gain number
function graph_voice:set_gain(gain) end

---@class audio_source
---@field playing boolean read only
---@field gain number
---@field pitch number
---@field lfe_send number the share sent to the low-frequency channel of a 5.1 or 7.1 layout, 0 to 1
---@field priority integer how much it matters, 0 to 255 (128 by default), when the mixer chooses the real voices
---@field concurrency string the concurrency group it plays in from its next play, by name; empty for none
---@field virtual boolean read only: whether its voice plays virtually, silent while more important ones play
---@field sound string the sound container it plays in place of its clip, by path; empty for none
---@field bus string the mixer bus it plays into, by name
---@field min_distance number a spatial source's full gain at or inside this distance
---@field max_distance number where the linear curve reaches silence and the others stop falling
---@field rolloff number how fast the linear, inverse and exponential curves fall
---@field curve "linear"|"inverse"|"exponential"|"custom" the shape of the gain's fall with distance
---@field curve_points vec2[] a custom curve's points, at most 8: the distance in x, the gain in y
---@field occlusion boolean whether bodies between the listener and a spatial source muffle it (physics builds)
---@field occlusion_gain_db number the gain when fully occluded, in decibels, -12 by default
---@field occlusion_cutoff number the low-pass cutoff when fully occluded, in Hz, 800 by default
---@field occlusion_radius number how far off the source the four outer occlusion rays aim, in metres
---@field occlusion_layers integer the mask of collision layers whose bodies occlude
---@field occlusion_time number seconds to ease most of the way to a new occlusion
---@field occlusion_amount number read only: how occluded the source is now, 0 (open) to 1
---@field doppler number how strongly its and the listener's velocities shift a spatial source's pitch, 0 for none (the default), 1 as in air
---@field cone_inner_angle number the full width, in degrees, of the cone around its forward axis heard at full gain
---@field cone_outer_angle number the full width, in degrees, beyond which it is heard at cone_outer_gain
---@field cone_outer_gain number its gain beyond the outer cone, 0 to 1
---@field cone_outer_cutoff number its low-pass cutoff beyond the outer cone, in Hz (20000: open)
---@field spread number its radius, in metres, within which it sounds all around the listener (0: a point)
---@field air_absorption_cutoff number the air's low-pass cutoff at air_absorption_distance, in Hz (20000: none)
---@field air_absorption_distance number the distance, in metres, the air's cutoff is reached at
---@field wind_gain number how much of its gain comes and goes with the wind's level at its node, 0 (the default) to 1
---@field wind_parameter string the parameter of its sound or graph the wind's level drives, by name; empty for none
---@field doppler_rate number read only: the playback-rate ratio Doppler gives its voice now
---@field velocity vec3 read only: the velocity its last pose gave, in metres a second
---@field apparent_position vec3 read only: where it seems to come from: its path's point on the portal on the listener's side while it plays in another room, else its node
---@field propagated boolean read only: whether it plays in another room than the listener, placed by its path through portals
---@field propagation_weight number read only: how much of it comes through portals rather than the wall, 0 to 1
---@field graph string the audio graph it plays in place of its clip and sound, by path; empty for none
local audio_source = {}
function audio_source:play() end
--- Fires the trigger name of the audio graph the source plays; nothing without one of that name.
---@param name string
function audio_source:trigger(name) end
--- Reports velocity (metres a second) for Doppler from now on in place of the one measured from the node's movement.
---@param velocity vec3
function audio_source:set_velocity(velocity) end
--- Measures the velocity from the node's movement again.
function audio_source:clear_velocity() end
--- Forgets the node's last position, so a teleport does not read as a burst of speed.
function audio_source:reset_velocity() end
function audio_source:stop() end
--- Sets a blend parameter its sound reads, live while it plays.
---@param name string
---@param value number
function audio_source:set_parameter(name, value) end
--- A blend parameter set on it; 0 when unset.
---@param name string
---@return number
function audio_source:parameter(name) end
--- Sets its own value of a switch its sound reads, from the switch's next choice.
---@param name string
---@param value string
function audio_source:set_switch(name, value) end

--- A play of a sound container (audio.play_sound).
---@class sound_instance
---@field playing boolean read only: whether a voice of it plays or waits to start
---@field voices integer read only: its voices playing now
local sound_instance = {}
function sound_instance:stop() end
---@param name string
---@param value number
function sound_instance:set_parameter(name, value) end
---@param name string
---@return number
function sound_instance:parameter(name) end
---@param name string
---@param value string
function sound_instance:set_switch(name, value) end
---@param position vec3
function sound_instance:set_position(position) end
---@param gain number
function sound_instance:set_gain(gain) end

--- An event of the audio middleware (FMOD, Wwise) a plugin plays in place of the mixer.
---@class audio_event
---@field playing boolean read only
---@field event string the middleware's name for the event; a new one plays from the next play()
---@field volume number a linear gain, 1 as authored
local audio_event = {}
function audio_event:play() end
--- Stops the event, letting it play out its fade unless the component says otherwise.
function audio_event:stop() end
--- Sets one of the event's parameters, kept for the next instance and live on this one.
---@param name string
---@param value number
function audio_event:set_parameter(name, value) end
--- The value the component holds for the parameter name, or nil.
---@param name string
---@return number?
function audio_event:parameter(name) end

-------------------------------------------------------------------------------
-- UI widgets.
-------------------------------------------------------------------------------

---@alias ui_anchor vec2|"top_left"|"top"|"top_right"|"left"|"center"|"right"|"bottom_left"|"bottom"|"bottom_right"

---@class widget_props
---@field anchor? ui_anchor
---@field pivot? ui_anchor
---@field position? vec2 pixels from the anchor
---@field rotation? number radians
---@field color? vec4 in [0, 1]

---@class panel_props: widget_props
---@field size? vec2 pixels, 100 by 100 by default

---@class label_props: widget_props
---@field font? string|asset a TrueType font's VFS path or a font asset; the engine's built-in font (engine:/fonts/DejaVuSans-ascii.ttf) by default
---@field font_size? number pixels, 16 by default
---@field text? string
---@field text_key? string the key of its text in the current locale, which the label follows (see localization)

---@class widget
---@field kind "panel"|"label" read only
---@field node node read only
---@field color vec4
---@field position vec2
---@field anchor vec2
---@field pivot vec2
---@field rotation number
---@field size vec2 a panel's
---@field text string a label's, or a text field's text; setting a label's stops it following its text_key, a text field's fires text_changed
---@field text_key string a label's key of its text in the current locale; "" for none
---@field font_size number a label's
---@field rich boolean whether a label's text is markup: [b], [i], [color=#rrggbb], [size=n] and [icon=name]
---@field width number a label's, read only
---@field disabled boolean whether it is in the :disabled state of its document's stylesheets
---@field value number a document toggle's (0 or 1), slider's, progress bar's or tab view's (its page) value; setting it fires value_changed
---@field scroll number a scroll or list view's scroll offset, in points from its content's top
---@field items integer a list view's number of items; setting it binds its rows again
---@field is_open boolean whether a dropdown shows its options, or a dialog shows; read only
---@field focused boolean whether it has the focus; read only
local widget = {}
---@return boolean
function widget:valid() end
--- Belongs to the behaviour whose hook set it; nil clears it. Deprecated: widget:on("click", ...) on a document's widget,
--- or widget:on("pointer_up", ...).
---@deprecated
---@param callback fun()?
function widget:on_click(callback) end
--- Deprecated: widget:on("pointer_enter", ...) and widget:on("pointer_leave", ...).
---@deprecated
---@param callback fun(over: boolean)?
function widget:on_hover(callback) end
--- Clips the widget to a rect of the drawable placed as a top-level widget is; nil unclips it.
---@param rect { anchor: ui_anchor?, pivot: ui_anchor?, position: vec2?, size: vec2? }?
function widget:set_clip(rect) end
--- Adds a class its document's stylesheets match (.name); restyles it before the next frame.
---@param name string
function widget:add_class(name) end
---@param name string
function widget:remove_class(name) end
---@param name string
---@return boolean
function widget:has_class(name) end
--- Sets or clears a state its document's stylesheets match: "hover", "pressed", "focus", "disabled" or "selected".
---@param state "hover"|"pressed"|"focus"|"disabled"|"selected"
---@param on boolean
function widget:set_state(state, on) end
---@param state "hover"|"pressed"|"focus"|"disabled"|"selected"
---@return boolean
function widget:has_state(state) end
--- Calls callback(value, widget) on each of a document widget's events: "click" (a button or toggle), "value_changed",
--- "bind" (a list view's row, widget, now shows item value, 0 first), or a text field's "text_changed" and "submit"
--- (Enter), whose value is the field's text. Or calls callback(event) with each input event that reaches the widget
--- (a ui_input): "pointer_down", "pointer_up", "pointer_move", "pointer_enter", "pointer_leave", "wheel", "drag",
--- "key_down", "key_up", "text", "navigate", "submit", "cancel", "focus" or "blur", at the widget and on its way back
--- up from a widget inside it, or with capture on its way down to one. Belongs to the behaviour whose hook set it.
---@param event "click"|"value_changed"|"bind"|"text_changed"|"submit"|"pointer_down"|"pointer_up"|"pointer_move"|"pointer_enter"|"pointer_leave"|"wheel"|"drag"|"key_down"|"key_up"|"text"|"navigate"|"cancel"|"focus"|"blur"
---@param callback fun(value: number|string|ui_input, widget: string?)
---@param capture boolean?
function widget:on(event, callback, capture) end
--- Clicks a document widget as the pointer does: a toggle flips, a dropdown opens or closes, and "click" fires.
function widget:click() end
--- Opens a dropdown (its options) or a dialog.
function widget:open() end
--- Closes a dropdown or a dialog.
function widget:close() end
--- Gives a control the focus (a text field, the keyboard), taking it from the widget that had it.
function widget:focus() end
--- Takes the keyboard from a text field that has it.
function widget:blur() end

--- The UI's input from code: what the navigation actions (ui_up, ui_down, ui_left, ui_right, ui_next, ui_previous,
--- ui_submit, ui_cancel), the keyboard and the pointer do.
ui = {}
--- Moves the focus that way, to the widget a style's nav-* names or the nearest one; next and previous follow paint
--- order. With nothing focused, focuses the first widget that takes the focus.
---@param direction "up"|"down"|"left"|"right"|"next"|"previous"
---@return boolean moved
function ui.navigate(direction) end
--- Presses the focused widget: a text field submits, any other widget is clicked.
---@return boolean
function ui.submit() end
--- Closes the open dropdowns, or takes the focus away.
---@return boolean
function ui.cancel() end
--- Presses and lets go of the pointer at a point of the drawable, in pixels.
---@param x number
---@param y number
function ui.click(x, y) end
--- The widget that has the focus, or nil.
---@return widget?
function ui.focused() end
--- Makes the camera's ray into the world, which world panels take the pointer by, follow the pointer ("pointer", the
--- default), the screen's centre ("crosshair") or nothing ("off").
---@param mode string
function ui.set_world_pointer(mode) end
--- What the camera's ray into the world follows: "pointer", "crosshair" or "off".
---@return string
function ui.world_pointer() end
--- Moves the pointer along a ray in the world onto the nearest world panel it meets (a gaze's, a hand's).
---@param origin vec3
---@param direction vec3
function ui.move_ray(origin, direction) end
--- Presses the pointer along a ray in the world.
---@param origin vec3
---@param direction vec3
function ui.press_ray(origin, direction) end
--- Lets go of the pointer along a ray in the world.
---@param origin vec3
---@param direction vec3
function ui.release_ray(origin, direction) end
--- Presses and lets go of the pointer along a ray in the world; the world panel it met, or nil.
---@param origin vec3
---@param direction vec3
---@return ui_panel?
function ui.click_ray(origin, direction) end
--- Pushes the UI document at path as a screen over the game's UI: modal by default (only it, and the screens over it,
--- take input; the focus under it is put away until it is popped; the game's actions are held but the UI's
--- navigation), or an overlay with modal = false.
---@param path string
---@param options { modal: boolean? }?
---@return ui_document
function ui.push_screen(path, options) end
--- Pops the top screen; false when there is none.
---@return boolean
function ui.pop_screen() end
--- A view model for UI documents' bindings (ui_document:set_view_model): a table of the fields given, whose
--- writes, and its nested tables' writes, update every widget bound to them before the next frame.
---@param fields table?
---@return table
function ui.view_model(fields) end
--- Turns reduced motion on or off: every UI transition and animation goes to its end at once.
---@param reduced boolean
function ui.set_reduced_motion(reduced) end
--- Whether reduced motion is on.
---@return boolean
function ui.reduced_motion() end
--- The accessibility tree of the UI shown (runtime/ui_accessibility.hpp): every document's widgets that mean
--- something, without what a modal screen covers. `nodes` lists them, each after its parent, as tables of `id`,
--- `role` ("button", "checkbox", "slider", "progress_bar", "text_field", "list", "list_item", "tab_list", "tab",
--- "combo_box", "option", "dialog", "text", "image", "group"), `name`, `description`, `value`, a slider's or
--- progress bar's `number`, `min`, `max` and `step`, `disabled`, `focused`, `selected`, `checked`, `expanded`,
--- `focusable`, `widget`, `parent` (an id; nil at the top) and `children` (ids); `by_widget` and `by_id` find them;
--- `roots` and `focus_order` are ids in order, `focused` the focused node's id or nil, and `revision` moves when, and
--- only when, what the tree holds changes.
---@return table
function ui.accessibility_tree() end

--- What a screen reader says (runtime/accessibility_bridge.hpp).
accessibility = {}

--- Has the screen reader say text: "polite" (the default) when it is idle, "assertive" at once.
---@param text string
---@param politeness? "polite"|"assertive"
function accessibility.announce(text, politeness) end

--- An input event of the UI as a handler of widget:on gets it, lent for the call.
---@class ui_input
---@field type string the event's name, as widget:on takes it
---@field phase "capture"|"target"|"bubble"
---@field target string the widget it is dispatched to
---@field current string the widget whose handler is running
---@field x number the pointer's place, in drawable pixels
---@field y number
---@field dx number how far the pointer moved, or the wheel turned (y)
---@field dy number
---@field pointer integer 0 for the mouse, a finger's id plus 1 for a finger
---@field button string the mouse button's name
---@field key string the key's name
---@field text string the text typed
---@field stopped boolean
---@field default_prevented boolean
local ui_input = {}
--- Ends the event's journey after the handlers at the current widget.
function ui_input:stop() end
--- Keeps the widget's own reaction from happening: a button's click, a slider's drag, a text field's edit.
function ui_input:prevent_default() end
--- Sends the pointer's events to the current widget until the press ends.
function ui_input:capture_pointer() end

--- A world panel (node:ui_panel()): a UI document drawn into a texture of width x height pixels and shown on a
--- quad in the node's Y-Z plane facing its +X axis. A change of a setting takes effect at rebuild().
---@class ui_panel
---@field document string the VFS path of the .ui.json file it shows
---@field width integer the texture's width in pixels, at most the device's largest texture
---@field height integer the texture's height in pixels, at most the device's largest texture
---@field size number the quad's width in metres, along the node's Y axis, above 0
---@field scale number the pixels a point of the document's styles takes, above 0
---@field lit boolean whether the scene's lights light it
---@field two_sided boolean whether it shows from behind as well
---@field background vec4 the colour the texture is cleared to, linear (the quad is opaque)
---@field font string the font of a label the document gives none; "" for the engine's
---@field world_size vec2 the quad's width and height in metres (read-only)
---@field active boolean whether it is activated and shows: the focus and the navigation move among its widgets, or move on a modal screen over it until the screen goes (read-only)
local ui_panel = {}
--- The document the panel shows, its widgets by name; nil before it is built.
---@return ui_document?
function ui_panel:ui() end
--- Builds the panel again from its settings as they are now.
function ui_panel:rebuild() end
--- Gives the focus and the navigation (a gamepad's) to the panel's widgets, its first focused; false for a hidden panel.
--- Under a modal screen the focus stays on the screen, and the panel takes it as the screen is popped.
---@return boolean
function ui_panel:activate() end
--- Gives the focus and the navigation back to the screen's widgets.
function ui_panel:deactivate() end

--- A UI document shown on the screen where its node, raised by offset, is drawn (node:ui_anchor()).
---@class ui_anchor
---@field pivot vec2 the point of its box on the projected point, as fractions of the box from its top-left
---@field offset vec3 the point's offset from the node, in metres along the world's axes
---@field reference_distance number the distance it draws at its own size; 0 keeps that size
---@field max_distance number the distance beyond which it hides; 0 for none
---@field clamp_to_edge boolean whether a point off the screen or behind the camera is held at the screen's edge
---@field occlusion string "none" or "physics": a ray from the camera to its point that a body blocks fades it
---@field visible boolean whether it shows this frame (read-only)
---@field clamped boolean whether it is held at the screen's edge (read-only)
---@field occluded boolean whether a body hides its point (read-only)
---@field scale number the scale its distance gives it (read-only)
---@field opacity number its opacity, faded towards what it shows at (read-only)
---@field screen_point vec2 its point on the screen, in pixels from the top-left (read-only)
local ui_anchor = {}
--- The document it shows, its widgets by name; nil before it is built.
---@return ui_document?
function ui_anchor:ui() end
--- Builds its widgets again from its document.
function ui_anchor:rebuild() end

--- The widgets node:load_ui built, by name.
---@class ui_document
local ui_document = {}
--- The widget named name: a panel or a label with an element; nil for a group or an unknown name.
---@param name string
---@return widget?
function ui_document:widget(name) end
--- The node of the widget named name, or nil.
---@param name string
---@return node?
function ui_document:node(name) end
--- Every widget's name, in paint order.
---@return string[]
function ui_document:names() end
--- Swaps the document's theme for the stylesheet path (a .uistyle file), last in its cascade; nil or "" drops it.
---@param path string?
function ui_document:set_theme(path) end
--- Binds the document's widgets to a ui.view_model: their "bind" entries read it, and the two-way ones write the
--- player's changes into it; nil unbinds them.
---@param model table?
function ui_document:set_view_model(model) end
--- Plays the document's animation name on real time, in place of a play of it already running: options.speed
--- (negative plays backwards), options.reverse, options.loop (else the animation's own), options.on_event(name) for
--- each event its time passes and options.on_finished() once it ends. False for an animation the document lacks.
---@param name string
---@param options { speed: number?, reverse: boolean?, loop: boolean?, on_event: fun(name: string)?, on_finished: fun()? }?
---@return boolean
function ui_document:play(name, options) end
--- Stops the animation name, its widgets taking their own styles back; false when it was not playing.
---@param name string
---@return boolean
function ui_document:stop(name) end
--- Whether the animation name is playing.
---@param name string
---@return boolean
function ui_document:is_playing(name) end
--- Adds the animations of a .uianim.json file to the document's, each in place of one of the same name.
---@param path string
function ui_document:load_animations(path) end

-------------------------------------------------------------------------------
-- Scenes, prefabs and assets.
-------------------------------------------------------------------------------

---@class scene_loading
---@field done boolean read only: loaded or failed
---@field failed boolean read only
---@field error string? read only: why it failed, naming the file
---@field progress number read only: files read of files to read, 0 to 1
---@field files_read integer read only
---@field files_total integer read only
---@field name string read only: the name the scene loads under
---@field scene scene? read only: the scene, once loaded

scenes = {}
--- Loads a scene file, by VFS path or GUID, once the frame's update is done; emits "scene_loaded".
---@param path_or_guid string
---@param options? { additive: boolean? }
function scenes.load(path_or_guid, options) end
--- Loads a scene file, by VFS path or GUID, without blocking a frame: it and the asset files it names are read on the
--- I/O thread, then it is instantiated; poll the scene_loading for a loading screen.
---@param path_or_guid string
---@param options? { additive: boolean? }
---@return scene_loading
function scenes.load_async(path_or_guid, options) end
---@param scene_or_name scene|string
---@return boolean
function scenes.unload(scene_or_name) end
---@return scene
function scenes.active() end
---@param target scene
function scenes.set_active(target) end
---@return scene
function scenes.persistent() end
---@param name string
---@return scene?
function scenes.find(name) end
---@return scene[]
function scenes.loaded() end

---@class audio_bus
---@field name string read only
---@field parent string? read only: the parent bus's name, nil for master
---@field volume number linear gain, 1 leaves the bus as it is
---@field muted boolean
---@field level number read only: the peak that reached the bus in the last block, before its volume
---@field duck_gain number read only: the gain ducking gave the last block, 1 when not ducked
local audio_bus = {}
--- Appends an effect to the bus's chain (at most four), which runs on what the bus sums, before its volume:
--- { type = "eq"|"low_pass"|"high_pass"|"compressor"|"limiter"|"delay"|"reverb"|"convolution", <parameter> = value, ... };
--- a convolution names its impulse response by path: { type = "convolution", response = "audio/ir/hall.wav" }.
---@param params table
---@return audio_effect
function audio_bus:add_effect(params) end
--- The bus's effects, in the order they run.
---@return audio_effect[]
function audio_bus:effects() end

--- An effect on a bus. Every parameter is read and set by name; each type reads its own and ignores the rest,
--- and a value outside the parameter's range is clamped to it. Reading or setting one of a removed effect is an error.
---@class audio_effect
---@field type string read only: "eq", "low_pass", "high_pass", "compressor", "limiter", "delay", "reverb" or "convolution"
---@field bus string read only: the name of the bus it is on
---@field removed boolean read only
---@field frequency number eq, low_pass, high_pass: Hz
---@field q number eq, low_pass, high_pass: 0.1 to 20, 0.7071 a flat pass band
---@field gain_db number eq: the band's boost, or cut below 0, -24 to 24
---@field threshold_db number compressor, limiter: dB of full scale, -60 to 0
---@field ratio number compressor: 1 to 50
---@field attack number compressor: seconds
---@field release number compressor, limiter: seconds
---@field makeup_db number compressor: 0 to 24
---@field time number delay: seconds, up to 2
---@field feedback number delay: 0 to 0.95
---@field room_size number reverb: 0 to 1
---@field damping number reverb: 0 to 1
---@field mix number delay, reverb: the wet share, 0 to 1
---@field response string convolution: the impulse response's path (a WAV or Ogg clip), empty for none
---@field second_response string convolution: a second response played beside the first, empty for none
---@field pre_delay number convolution: seconds before the responses start, 0 to 1
---@field dry_gain number convolution: the input's gain in the output, 0 to 4
---@field wet_gain number convolution: the response's gain, 0 to 4
---@field second_wet_gain number convolution: the second response's gain, 0 to 4
local audio_effect = {}
--- Takes the effect off its bus.
function audio_effect:remove() end

audio = {}
--- Whether the audio output plays; in a browser, false until the first click, key or touch ("audio_unlocked").
---@return boolean
function audio.unlocked() end
--- The mixer bus named name ("master", "music", "effects", "voice", "ui" or one a game added), or nil.
---@param name string
---@return audio_bus?
function audio.bus(name) end
--- Adds a bus under parent (master by default); raises an error when it cannot.
---@param name string
---@param parent? string
---@return audio_bus
function audio.add_bus(name, parent) end
--- Ducks target while trigger is loud: { target, trigger, amount_db = -12, threshold_db = -40, attack = 0.05, release = 0.5 }.
---@param rule table
---@return integer
function audio.duck(rule) end
---@param id integer
function audio.remove_duck(id) end
--- Keeps a snapshot: each bus by name with a volume, or a table { volume, muted }.
---@param name string
---@param buses table<string, number|table>
function audio.define_snapshot(name, buses) end
--- Blends the buses to the snapshot over seconds (at once by default); false when there is no such snapshot.
---@param name string
---@param seconds? number
---@return boolean
function audio.apply_snapshot(name, seconds) end
--- Whether a snapshot blend is still moving a bus.
---@return boolean
function audio.blending() end
--- How the mix places a spatial voice: "panning" (stereo, the default) or "hrtf" (binaural, through the head model).
---@return string
function audio.spatialization() end
--- Places spatial voices as mode says ("panning" or "hrtf"), crossfading each playing voice; raises an error on
--- another name.
---@param mode string
function audio.set_spatialization(mode) end
--- The speakers the mix plays to (the audio.speakers setting): "stereo", "headphones", "quad", "5.1" or "7.1".
---@return string
function audio.speakers() end
--- The channels the mix runs at: its speakers'.
---@return integer
function audio.channels() end
--- The channels the device was opened with: the mix's, or fewer the mix is folded into; 0 with no device.
---@return integer
function audio.output_channels() end
--- How many voices the last mixed block placed through the head model.
---@return integer
function audio.binaural_voices() end
--- Defines the concurrency group name, or changes it: at most max_voices of the voices played in it at once,
--- one more stopping the oldest, quietest, farthest or lowest-priority voice (the oldest by default), or refused.
---@param name string
---@param max_voices integer
---@param rule? "oldest"|"quietest"|"farthest"|"lowest_priority"|"refuse"
function audio.define_concurrency(name, max_voices, rule) end
--- Plays a sound container (a .sound.json path or GUID): at a position, spatially, when options give one, with
--- options' gain, pitch, min_distance, max_distance, priority, bus, parameters (name = value) and switches
--- (name = value); unscaled plays it at real time whatever the game's time scale (a pause menu's sounds).
--- Nil when it started nothing (a switch with no child for its value).
---@param sound string
---@param options? { position: vec3?, gain: number?, pitch: number?, unscaled: boolean?, min_distance: number?, max_distance: number?, priority: integer?, bus: string?, parameters: table<string, number>?, switches: table<string, string>? }
---@return sound_instance?
function audio.play_sound(sound, options) end
--- Plays an audio graph (a .audiograph.json path or GUID), a procedural sound, until stopped or for options'
--- duration in seconds: at a position, spatially, when options give one, with options' gain, min_distance,
--- max_distance, priority, bus and parameters (name = value); unscaled plays it at real time whatever the game's
--- time scale. Nil when the mixer refused it.
---@param graph string
---@param options? { position: vec3?, gain: number?, unscaled: boolean?, min_distance: number?, max_distance: number?, priority: integer?, bus: string?, duration: number?, parameters: table<string, number>? }
---@return graph_voice?
function audio.play_graph(graph, options) end
--- Sets the global value of a switch, which every sound's switch of that name reads where its source sets none.
---@param name string
---@param value string
function audio.set_switch(name, value) end
--- The global value of a switch; empty when unset.
---@param name string
---@return string
function audio.switch(name) end

--- Interactive music (a .music.json file): segments of stems in lock step, states, transitions and stingers on the
--- beat, on the mixer's music bus. Its beats and bars reach events.on as "music_beat" and "music_bar".
music = {}
--- Plays the music at path (or GUID) from its state, its first segment starting a moment from now.
---@param path string
---@param state string
---@return boolean played
function music.play(path, state) end
--- Moves the music to a state on the boundary its transition names (the next bar unless it names another).
---@param state string
---@return boolean
function music.set_state(state) end
--- The state last asked for; empty with no music playing.
---@return string
function music.state() end
---@return boolean
function music.playing() end
--- Fades the music out over seconds (at once by default) and ends it.
---@param seconds? number
function music.stop(seconds) end
--- Sets a parameter the stems following it read (an intensity, say).
---@param name string
---@param value number
function music.set_parameter(name, value) end
---@param name string
---@return number
function music.parameter(name) end
--- Plays a stinger on its next beat or bar: the mix frame it starts on, or nil.
---@param name string
---@return integer?
function music.stinger(name) end
--- The mix frames of a beat of the playing music; 0 with none.
---@return number
function music.beat_frames() end
--- The mix's clock: the frames it has rendered so far.
---@return integer
function music.frame() end

--- Spoken lines (.dialogue.json files): each line's audio in the locale shown, one line at a time on each channel by
--- priority, on the mixer's voice bus. Its subtitles reach events.on as "dialogue_line_started" (sent again,
--- relocalized, when the locale changes), "dialogue_line_finished" and "dialogue_line_interrupted".
dialogue = {}
--- Says the line id: spoken from options' node (spatially, following it) or in no place, on options' channel or the
--- line's own. A higher priority interrupts the channel's line, an equal or lower one waits (a droppable lower one is
--- dropped). The play's id, which its events carry, or nil for a line dropped.
---@param id string
---@param options? { node: node?, channel: string?, gain: number?, min_distance: number?, max_distance: number? }
---@return integer?
function dialogue.say(id, options) end
--- Fades out the line channel plays and drops the lines waiting on it; every channel without one.
---@param channel? string
function dialogue.stop(channel) end
--- The id of the line channel ("main" by default) plays, or nil.
---@param channel? string
---@return string?
function dialogue.current(channel) end
--- The lines waiting on channel ("main" by default).
---@param channel? string
---@return integer
function dialogue.queued(channel) end
--- The voices playing now: those the mix plays and those virtual, silent until one is important enough.
---@return {real: integer, virtual: integer}
function audio.voice_counts() end
--- The most voices the mix plays at once (the audio.max_voices setting).
---@return integer
function audio.max_voices() end
--- Sets the most voices the mix plays at once, 1 to 64, from the next frame.
---@param count integer
function audio.set_max_voices(count) end
--- Writes the built-in buses' volumes and the spatialization to the user's settings file, for the next start.
---@return boolean
function audio.save_settings() end
--- The name of the audio middleware playing in place of the mixer ("fmod", "wwise"), or nil for the mixer.
---@return string?
function audio.middleware() end
--- Loads a bank of the audio middleware from its VFS path; false when it cannot. Raises an error without a middleware.
---@param path string
---@return boolean
function audio.load_bank(path) end
--- Unloads a bank load_bank loaded; nothing without a middleware.
---@param path string
function audio.unload_bank(path) end
--- Sets a global parameter of the audio middleware; nothing without a middleware.
---@param name string
---@param value number
function audio.set_parameter(name, value) end

saves = {}
--- Saves the loaded levels to a slot, written in the background; emits "save_written" ({ slot, ok, error }).
---@param slot string 1 to 64 letters, digits, '_' or '-'
---@return boolean
function saves.save(slot) end
--- Loads a slot once it is read, between frames; emits "save_loaded" ({ slot, ok, error }).
---@param slot string
---@return boolean
function saves.load(slot) end
---@param slot string
---@return boolean
function saves.exists(slot) end
---@param slot string
---@return boolean
function saves.remove(slot) end
--- The slots that hold a save, by name.
---@return string[]
function saves.list() end
--- Whether a save or a load is in flight.
---@return boolean
function saves.busy() end
--- The game's data version, written into every save and handed to every on_load.
---@return integer
function saves.game_version() end
---@param version integer
function saves.set_game_version(version) end

prefab = {}
--- Builds a prefab file under parent (by default the calling script's scene root) and returns its root.
---@param path_or_guid string
---@param parent? node
---@return node
function prefab.instantiate(path_or_guid, parent) end

---@class asset
---@field kind "mesh"|"texture"|"audio"|"font"|"model" read only
---@field path string read only: what an asset field takes
---@field guid string? read only
---@field loaded boolean read only

assets = {}
---@param path_or_guid string
---@param options? { linear: boolean? }
---@return asset
function assets.texture(path_or_guid, options) end
---@param path_or_guid string
---@return asset
function assets.font(path_or_guid) end
--- Every font falls back to these fonts, in order, for a codepoint it has no glyph for (Japanese, Arabic, ...);
--- text laid out from then on uses them. An empty table removes the chain.
---@param fonts (string|asset)[] font files by path or GUID, or font assets
function assets.set_fallback_fonts(fonts) end
---@param path_or_guid string
---@return asset
function assets.audio(path_or_guid) end
--- A procedural shape's key, or "gltf:<model file>#mesh<i>/prim<j>".
---@param reference string
---@return asset
function assets.mesh(reference) end
--- Starts loading a glTF model (.gltf / .glb) in the background; node:add_model spawns it.
---@param path_or_guid string
---@return asset
function assets.model(path_or_guid) end
---@param path string
---@return string?
function assets.guid_of(path) end
---@param guid string
---@return string?
function assets.path_of(guid) end

--- A material instance; give it to a mesh with node:add_component("mesh", { mesh = ..., material = m }).
---@class material
---@field template string read only: the template it was made from
---@field opacity number
---@field blending "none"|"normal"|"additive"|"subtractive"|"multiply"
---@field transparent boolean
---@field double_sided boolean
---@field wireframe boolean
---@field depth_test boolean
---@field depth_write boolean
---@field fog boolean
---@field order_independent boolean a transparent surface blends order-independently instead of in the sorted queue
---@field translucent_shadow "opaque"|"dithered"|"colored" how a transparent surface casts its shadow: as an opaque one, dithered by its opacity, or filtering the light by its colour
---@field reactive number how far a temporal upscaler trusts the current frame where the surface is drawn, 0 to 1 (0: not at all)
local material = {}
--- A parameter the template declares, or a built-in template's own setting (a standard material's
--- base_color, metalness, roughness, emissive, ...; a phong material's diffuse, specular, shininess; a basic,
--- line or instanced material's color; a points material's color, size and size_attenuation; a standard
--- material's instanced flag; an eye's pupil_size, iris_color, sclera_color, iris_radius, iris_depth, ior and the rest
--- of its look): a number, a boolean, a vec2,
--- vec3 or vec4, or a colour as a vec3 or vec4.
---@param name string
---@param value number|boolean|vec2|vec3|vec4
function material:set(name, value) end
--- A declared parameter's components from x on (or an eye's look setting), or nil when there is none of that name.
---@param name string
---@return vec4?
function material:get(name) end
--- Binds a texture to a declared slot (or a standard material's albedo_map, normal_map, ...).
---@param slot string
---@param texture asset|render_texture|string a texture asset, a render texture or a texture file's path
function material:set_texture(slot, texture) end
---@param slot string
---@return boolean
function material:clear_texture(slot) end
---@param name string
---@param enabled boolean
function material:set_keyword(name, enabled) end
---@param name string
---@return boolean
function material:has_keyword(name) end

materials = {}
--- A new instance of the registered template, owned by the script (and whatever mesh draws with it); the "eye" and
--- "eye_occlusion" templates register the first time.
---@param template_name string
---@return material
function materials.create(template_name) end
--- A new instance of the template of the material graph named by its path under shaders/
--- ("shaders/<path>.matgraph.json") or its GUID, owned by the script; registers the template the first time.
---@param graph string
---@return material
function materials.from_graph(graph) end
--- The names of the registered templates.
---@return string[]
function materials.templates() end

-------------------------------------------------------------------------------
-- Physics, events, input, time and the log.
-------------------------------------------------------------------------------

---@class raycast_hit
---@field node node
---@field point vec3
---@field normal vec3
---@field distance number
---@field trigger boolean

physics = {}
--- Every collider layer.
---@type integer
physics.all_layers = 0
---@param origin vec3
---@param direction vec3
---@param max_distance number
---@param layer_mask? integer bit 1 << layer for each layer seen
---@param include_triggers? boolean
---@return raycast_hit?
function physics.raycast(origin, direction, max_distance, layer_mask, include_triggers) end
---@param center vec3
---@param radius number
---@param layer_mask? integer
---@param include_triggers? boolean
---@return node[]
function physics.overlap_sphere(center, radius, layer_mask, include_triggers) end
---@param center vec3
---@param half_extents vec3
---@param rotation? quat
---@param layer_mask? integer
---@param include_triggers? boolean
---@return node[]
function physics.overlap_box(center, half_extents, rotation, layer_mask, include_triggers) end
--- The capsule runs along the local z of rotation: a cylinder reaching half_height either side of center,
--- capped by hemispheres of radius.
---@param center vec3
---@param radius number
---@param half_height number
---@param rotation? quat
---@param layer_mask? integer
---@param include_triggers? boolean
---@return node[]
function physics.overlap_capsule(center, radius, half_height, rotation, layer_mask, include_triggers) end
--- The first body a sphere moving from center along direction meets within max_distance; one it starts out
--- touching is hit at distance 0.
---@param center vec3
---@param radius number
---@param direction vec3
---@param max_distance number
---@param layer_mask? integer
---@param include_triggers? boolean
---@return raycast_hit?
function physics.sphere_cast(center, radius, direction, max_distance, layer_mask, include_triggers) end
---@param center vec3
---@param half_extents vec3
---@param rotation quat? nil for none
---@param direction vec3
---@param max_distance number
---@param layer_mask? integer
---@param include_triggers? boolean
---@return raycast_hit?
function physics.box_cast(center, half_extents, rotation, direction, max_distance, layer_mask, include_triggers) end
---@param center vec3
---@param radius number
---@param half_height number
---@param rotation quat? nil for none
---@param direction vec3
---@param max_distance number
---@param layer_mask? integer
---@param include_triggers? boolean
---@return raycast_hit?
function physics.capsule_cast(center, radius, half_height, rotation, direction, max_distance, layer_mask,
                              include_triggers) end
--- The collision layer of that name in the physics settings, or its number written out; nil for none.
---@param name string
---@return integer?
function physics.layer(name) end
--- The layer mask of the layers given by name or number; an unknown name is an error.
---@param ... string|integer
---@return integer
function physics.mask(...) end
--- Whether the collision matrix lets bodies on the two layers meet.
---@param a string|integer
---@param b string|integer
---@return boolean
function physics.layers_collide(a, b) end

-------------------------------------------------------------------------------
-- Localisation.
-------------------------------------------------------------------------------

--- The engine's settings an options screen offers, by key, "<section>.<field>" as the settings file nests them
--- ("graphics.render_scale"), in the sections audio, graphics, localization, post, shadows, ui and window alone, but
--- for the developer's switches among them (the device and its debugging, the path tracer, the debug views, the
--- headless and threading switches). A change reaches what reads the settings as it runs; what reads them as it
--- starts (the renderer's scale, the window's size, the audio's buses: audio.save_settings saves those) takes it at
--- the next start.
settings = {}
--- The setting's value; an error for an unknown key or one of another section.
---@param key string
---@return boolean|number|string
function settings.get(key) end
--- Sets the setting, held to its type and range as a settings file's value is.
---@param key string
---@param value boolean|number|string
---@return boolean set false, logged, when the value is refused
function settings.set(key, value) end
--- Writes the fields of the section settings.set changed into the user's settings file, keeping the rest of it.
---@param section string "graphics"
---@return boolean saved false when there is no settings file or it cannot be written
function settings.save(section) end

localization = {}
--- The key's text in the current locale, else in the default locale; the key itself when neither has it.
---@param key string
---@return string
function localization.text(key) end
--- Whether the current locale, or the default locale, has the key's text.
---@param key string
---@return boolean
function localization.has(key) end
--- The locale shown, normalised ("pt-br").
---@return string
function localization.locale() end
--- The locale whose text stands in for a key the shown one lacks.
---@return string
function localization.default_locale() end
--- The locales the game's string tables hold, in order.
---@return string[]
function localization.locales() end
--- Shows another locale: every label with a text_key follows, then "locale_changed" is emitted.
---@param locale string
function localization.set_locale(locale) end

-------------------------------------------------------------------------------
-- Content chunks.
-------------------------------------------------------------------------------

---@class content_chunk
---@field name string
---@field requires string[] the chunks it needs mounted besides the base one
---@field ships boolean whether the game ships with it, or it is a downloadable pack
---@field installed boolean whether its content is beside the game's
---@field owned boolean whether the player owns it
---@field mounted boolean whether its files and assets are readable

content = {}
--- Every chunk the project names besides the base one, in its order.
---@return content_chunk[]
function content.chunks() end
--- Whether the chunk's content is beside the game's.
---@param name string
---@return boolean
function content.is_installed(name) end
--- Whether the player owns the chunk.
---@param name string
---@return boolean
function content.is_owned(name) end
--- Whether the chunk's files and assets are readable.
---@param name string
---@return boolean
function content.is_mounted(name) end
--- Mounts the chunk, then "chunk_mounted" ({name}) is emitted; true, or false and the reason.
---@param name string
---@return boolean mounted
---@return string? reason
function content.mount(name) end
--- The version the base content is at with its content patches mounted (project.json's content_version, then each
--- patch's); nil when it names none.
---@return string?
function content.version() end

-------------------------------------------------------------------------------
-- Mass crowds.
-------------------------------------------------------------------------------

---@alias crowd_agent integer an agent's handle; reads as gone once the agent is despawned
---@alias crowd_level "full"|"reduced"|"minimal"

---@class crowd_archetype_options
---@field name string
---@field radius? number how much room an agent takes (0.3 m)
---@field max_speed? number the fastest it moves (1.4 m/s)
---@field max_acceleration? number the fastest it speeds up or slows down (4 m/s²)
---@field arrival_radius? number how near its goal it stops (0.5 m)
---@field promoted_prefab? string the prefab a promoted agent is made from; a plain node without
---@field promoted_tree? string the behaviour tree a promoted agent runs, its blackboard's crowd_goal where it was going

---@class crowd_agent_state
---@field archetype string its archetype's name
---@field position vec3
---@field velocity vec3
---@field movement "none"|"goal"|"lane"|"flow" which way it goes
---@field goal? vec3 its goal, when it goes to one
---@field arrived boolean whether it reached its goal, its lane's last end or its flow field's goal, and stopped there
---@field lane? integer the lane it is on, when it is on one
---@field lane_distance? number how far along its lane it is
---@field flow? integer the flow field it goes down, when it goes down one
---@field level crowd_level its level of detail
---@field promoted boolean whether it is a full node now
---@field steps integer how many times it has moved

---@class crowd_lane_options
---@field width? number how wide it is: its agents spread across it (2 m)
---@field speed_limit? number the fastest its agents move; 0 for their archetypes' own

---@class crowd_box
---@field min vec3
---@field max vec3

---@class crowd_flow_field_options
---@field goal vec3 where its agents go
---@field min vec3 the grid's lowest corner
---@field max vec3 the grid's highest corner
---@field cell_size? number the side of a cell (1 m)
---@field navigation? boolean whether the navigation mesh says which cells are walkable (with the engine's physics)
---@field blocked? crowd_box[] boxes whose cells are blocked

---@class crowd_lod
---@field automatic? boolean whether the levels follow the distance to the viewers; off, scripts set them
---@field follow_players? boolean whether the engine makes the viewers the players' pawns, else the camera
---@field reduced_distance? number beyond it an agent is reduced (40 m)
---@field minimal_distance? number beyond it an agent is minimal (120 m)
---@field margin? number how much farther an agent must be to go to the farther level (4 m)
---@field reduced_interval? integer a reduced agent moves every this many updates (4)
---@field minimal_interval? integer a minimal agent moves every this many updates, only along a lane (16)

---@class crowd_promotion
---@field automatic? boolean whether agents near a viewer are promoted and demoted by distance
---@field promote_distance? number within it an agent is promoted (12 m)
---@field demote_distance? number beyond it a promoted agent is demoted (16 m)
---@field max_promoted? integer the most agents promoted at once, the nearest first (32)

---@class crowd_avoidance
---@field enabled? boolean
---@field margin? number the room kept between two agents' radii (0.1 m)
---@field strength? number how hard a neighbour pushes, as a share of the agent's top speed
---@field iterations? integer the passes that move overlapping agents apart (4)

crowd = {}
--- Adds an archetype, or replaces the one of its name; its id.
---@param options crowd_archetype_options
---@return integer
function crowd.add_archetype(options) end
--- The id of the archetype of that name, or nil.
---@param name string
---@return integer?
function crowd.archetype(name) end
--- Spawns an agent of the archetype (its name or id) at position, standing, with no goal. It belongs to the engine
--- and not to a scene, so it lives on when the scene goes: a script despawns what it spawned in on_destroy.
---@param archetype string|integer
---@param position vec3
---@return crowd_agent
function crowd.spawn(archetype, position) end
--- Spawns an agent of the archetype at each position, in order, which live on as those of crowd.spawn do.
---@param archetype string|integer
---@param positions vec3[]
---@return crowd_agent[]
function crowd.spawn_many(archetype, positions) end
--- Despawns the agent; false when it was already gone.
---@param agent crowd_agent
---@return boolean
function crowd.despawn(agent) end
--- Despawns every agent.
function crowd.clear() end
--- Whether the agent is alive.
---@param agent crowd_agent
---@return boolean
function crowd.alive(agent) end
--- How many agents live, of every archetype or of one.
---@param archetype? string|integer
---@return integer
function crowd.count(archetype) end
--- Sends the agent to goal; false when it is gone.
---@param agent crowd_agent
---@param goal vec3
---@return boolean
function crowd.set_goal(agent, goal) end
--- Stops the agent where it is and forgets its goal; false when it is gone.
---@param agent crowd_agent
---@return boolean
function crowd.clear_goal(agent) end
--- Moves the agent to position, stopped, its goal kept; false when it is gone.
---@param agent crowd_agent
---@param position vec3
---@return boolean
function crowd.place(agent, position) end
--- Puts the agent on a lane where it passes nearest, to follow it, or stops it with nil; false when it is gone or the
--- lane is none.
---@param agent crowd_agent
---@param lane? integer
---@return boolean
function crowd.set_lane(agent, lane) end
--- Sends the agent down a flow field, or stops it with nil; false when it is gone or the field is none.
---@param agent crowd_agent
---@param field? integer
---@return boolean
function crowd.set_flow(agent, field) end
--- Gives the agent a level of detail; false when it is gone.
---@param agent crowd_agent
---@param level crowd_level
---@return boolean
function crowd.set_level(agent, level) end
--- The agent's state, or nil when it is gone.
---@param agent crowd_agent
---@return crowd_agent_state?
function crowd.get(agent) end
--- The agent's position, or nil when it is gone.
---@param agent crowd_agent
---@return vec3?
function crowd.position(agent) end
--- The agent's velocity, or nil when it is gone.
---@param agent crowd_agent
---@return vec3?
function crowd.velocity(agent) end
--- Whether the agent reached its goal and stopped there.
---@param agent crowd_agent
---@return boolean
function crowd.arrived(agent) end
--- The agents within radius of position, of one archetype when it is given, in handle order.
---@param position vec3
---@param radius number
---@param archetype? string|integer
---@return crowd_agent[]
function crowd.query(position, radius, archetype) end
--- Adds a lane through the points, first to last; its id. It leads into every lane starting near its end.
---@param points vec3[]
---@param options? crowd_lane_options
---@return integer
function crowd.add_lane(points, options) end
--- Removes the lane; its agents stop. False when it is no lane.
---@param lane integer
---@return boolean
function crowd.remove_lane(lane) end
--- Every lane's id, in order.
---@return integer[]
function crowd.lanes() end
--- The lanes the lane leads into at its end, in order.
---@param lane integer
---@return integer[]
function crowd.lane_next(lane) end
--- The lane's length along its spline; 0 for no lane.
---@param lane integer
---@return number
function crowd.lane_length(lane) end
--- The lane the node's crowd_lane component made, or nil.
---@param node node
---@return integer?
function crowd.lane_of(node) end
--- Builds a flow field to a goal over a grid; its id.
---@param options crowd_flow_field_options
---@return integer
function crowd.flow_field(options) end
--- Removes the flow field; its agents stop. False when it is no field.
---@param field integer
---@return boolean
function crowd.remove_flow_field(field) end
--- Sets how agents avoid one another; the fields left out keep their values.
---@param options crowd_avoidance
function crowd.set_avoidance(options) end
--- How agents avoid one another.
---@return crowd_avoidance
function crowd.avoidance() end
--- Whether tools builds draw the lanes and flow fields.
---@param enabled boolean
function crowd.set_debug_draw(enabled) end
---@return boolean
function crowd.debug_draw() end
--- Sets how the levels of detail are set and how often each moves; the fields left out keep their values.
---@param options crowd_lod
function crowd.set_lod(options) end
--- How the levels of detail are set.
---@return crowd_lod
function crowd.lod() end
--- Sets where the levels and the promotion measure from (the engine sets them every frame while follow_players is on).
---@param positions vec3[]
function crowd.set_viewers(positions) end
--- Where the levels and the promotion measure from.
---@return vec3[]
function crowd.viewers() end
--- Sets when agents are promoted and demoted by distance; the fields left out keep their values.
---@param options crowd_promotion
function crowd.set_promotion(options) end
--- When agents are promoted and demoted by distance.
---@return crowd_promotion
function crowd.promotion() end
--- Makes the agent a full node of the active scene: the node, or nil when it is gone or already promoted.
---@param agent crowd_agent
---@return node?
function crowd.promote(agent) end
--- Hands the agent back to the crowd from its node, which goes; false when it was not promoted.
---@param agent crowd_agent
---@return boolean
function crowd.demote(agent) end
--- The node the agent is promoted to, or nil.
---@param agent crowd_agent
---@return node?
function crowd.promoted_node(agent) end
--- How many agents are promoted.
---@return integer
function crowd.promoted_count() end
--- The agent a promoted node stands for, or nil.
---@param node node
---@return crowd_agent?
function crowd.agent_of(node) end

-------------------------------------------------------------------------------
-- The streamed world.
-------------------------------------------------------------------------------

---@class world_cell
---@field name string the cell's name in the world file
---@field grid string the name of the grid it streams on
---@field scene string the name of the scene it loads as ("world:<name>")
---@field state "unloaded"|"reading"|"parsing"|"ready"|"loaded"|"failed" ("loaded": instantiated, activated or not)
---@field activated boolean whether it is loaded and activated: it runs and draws (a loaded one waits disabled)
---@field hlod "unloaded"|"reading"|"parsing"|"ready"|"loaded"|"failed" its HLOD's state ("loaded": drawn)
---@field gap number how far it lies outside the nearest streaming source's reach on its grid (0 or less: within it)
---@field priority integer the highest priority among the sources within reach of it (0 when none is)
---@field min vec3 its box's lowest corner
---@field max vec3 its box's highest corner

---@class world_stats
---@field ms number the main-thread milliseconds the streamer's last update took
---@field peak_ms number the most an update took since the world loaded
---@field loaded integer cells loaded now, activated or not
---@field activated integer cells activated now
---@field pending integer cells and coarser HLOD nodes reading, parsing or waiting to be instantiated now
---@field hlods integer cells' HLODs drawn now
---@field peak_hlods integer the most HLODs drawn at once since the world loaded
---@field peak_loaded integer the most cells loaded at once since the world loaded
---@field cells_loaded integer cells instantiated since the world loaded
---@field cells_unloaded integer cells unloaded since the world loaded
---@field sources integer the sources the last update streamed around: nodes, node-less ones and the camera
---@field parts integer cells' parts of data layers loaded now, activated or not
---@field parts_activated integer cells' parts of data layers activated now
---@field hlod_nodes integer HLODs of the coarser levels drawn now
---@field grids world_grid_stats[] each grid's part, in the world's order of grids

---@class world_grid_stats
---@field name string the grid's name
---@field ms number the main-thread milliseconds the grid's work took in the last update
---@field peak_ms number the most the grid's work took in an update since the world loaded
---@field loaded integer its cells loaded now, activated or not
---@field activated integer its cells activated now
---@field pending integer its cells reading, parsing or waiting to be instantiated now
---@field peak_loaded integer the most of its cells loaded at once since the world loaded

world = {}
--- Loads the world file a GUID or path names, in place of any world, at the next update; false (logged) when it
--- cannot be read or parsed.
---@param reference string
---@return boolean
function world.load(reference) end
--- Sorts the objects of a world edited as one, the world file at path under the loose content root, into its cells
--- and persistent level, and writes them and the world; an error when there is no loose content or it fails.
---@param path string
function world.partition(path) end
--- Unloads the world's cells and persistent level at the next update.
function world.unload() end
--- Whether a world is loaded or asked for.
---@return boolean
function world.loaded() end
--- Every cell of the loaded world, in its order.
---@return world_cell[]
function world.cells() end
--- Adds a streaming source with no node at a world position, loading the cells within radius on a grid without a
--- loading range; returns its id. Node-less sources outlive the world and are not saved.
---@param position vec3
---@param radius number
---@param options? { activation_radius?: number, priority?: integer }
---@return integer
function world.add_source(position, radius, options) end
--- Moves a node-less source; false for an id that names none.
---@param id integer
---@param position vec3
---@return boolean
function world.move_source(id, position) end
--- Gives a node-less source new settings, as add_source takes them; false for an id that names none.
---@param id integer
---@param radius number
---@param options? { activation_radius?: number, priority?: integer }
---@return boolean
function world.set_source(id, radius, options) end
--- Takes a node-less source away; false for an id that names none.
---@param id integer
---@return boolean
function world.remove_source(id) end
--- What the streamer did.
---@return world_stats
function world.stats() end
--- Sets a data layer of the world loaded or asked for to "unloaded", "loaded" (in, disabled) or "activated"; its
--- parts in the loaded cells follow from the next update, then "data_layer_streamed" ({name, state}) is emitted.
--- False for a layer the world has not.
---@param name string
---@param state "unloaded"|"loaded"|"activated"
---@return boolean
function world.set_layer(name, state) end
--- A data layer's state, or nil for a layer the world has not.
---@param name string
---@return "unloaded"|"loaded"|"activated"|nil
function world.layer(name) end

-------------------------------------------------------------------------------
-- Navigation.
-------------------------------------------------------------------------------

--- Which polygons a navigation query or agent walks, and what each area costs it; every key optional.
---@class navigation_filter
---@field agent_type string? The agent type (navigation.agent_types in the settings) whose mesh it walks.
---@field include string[]? Flags of which a polygon must carry one; every flag when left out.
---@field exclude string[]? Flags a polygon must carry none of.
---@field costs table<string, number>? Area names to the cost each puts in place of the settings'.

navigation = {}
--- Whether the navigation mesh (a "navmesh" component's scene's), or an agent type's, is built.
---@param agent_type string?
---@return boolean
function navigation.ready(agent_type) end
--- The points of the path from one point to another over the navigation mesh, or nil when there is none; to a
--- destination on a streamed world's cell that is not loaded, the path over the loaded mesh and then the portals of
--- the world's coarse route and the destination (navigation.plan_path says how much of it is walked).
---@param from vec3
---@param to vec3
---@param filter navigation_filter?
---@return vec3[]?
function navigation.find_path(from, to, filter) end
--- A path over the navigation mesh and how it ends.
---@class navigation_path
---@field points vec3[] The points of the path.
---@field detailed integer How many of the points, from the first, are walked over the loaded navigation mesh; the
--- rest are the portals of a streamed world's coarse graph the path crosses beyond it and the destination.
---@field complete boolean Whether it reaches the destination, not only the ground nearest it.
---@field ends_unloaded boolean Whether the destination is on a streamed world's cell that is not loaded, so the path
--- goes on past the loaded mesh as the world's coarse route, or without one ends at the loaded ground nearest it.
--- The path from one point to another over the navigation mesh and how it ends, or nil when there is none; a
--- destination on a streamed world's cell that is not loaded gives the path over the loaded mesh and then the route
--- over the world's coarse graph beyond it, or without one the path to the loaded ground nearest it.
---@param from vec3
---@param to vec3
---@param filter navigation_filter?
---@return navigation_path?
function navigation.plan_path(from, to, filter) end
--- The point of the navigation mesh nearest a point, or nil when none is near.
---@param point vec3
---@param filter navigation_filter?
---@return vec3?
function navigation.nearest(point, filter) end
--- Where a walk over the navigation mesh from one point towards another meets a wall, or a polygon the filter
--- leaves out, or nil when it reaches it.
---@param from vec3
---@param to vec3
---@param filter navigation_filter?
---@return vec3?
function navigation.raycast(from, to, filter) end
--- The points of a path through the navigation volume ("nav_volume" component) that holds both points, or nil.
---@param from vec3
---@param to vec3
---@return vec3[]?
function navigation.find_flying_path(from, to) end
--- Whether a navigation volume is built: any, or one that holds the point.
---@param point vec3?
---@return boolean
function navigation.volume_ready(point) end
--- Writes the navigation volume of a node's "nav_volume" component, as built now, to a .navvolume file; its node count.
---@param volume_node node
---@param path string
---@return integer
function navigation.bake_volume(volume_node, path) end
--- Builds the whole navigation mesh again now; false when there is nothing to build it from.
---@return boolean
function navigation.rebuild() end
--- Draws the navigation mesh, its links and the agents' paths, in tools builds.
---@param enabled boolean
function navigation.set_debug_draw(enabled) end
---@return boolean
function navigation.debug_draw() end
--- Writes the navigation mesh, baked, to a .navmesh file a "navmesh" component's baked field names; its tile count.
---@param path string
---@return integer
function navigation.bake(path) end

-------------------------------------------------------------------------------
-- The gameplay framework: the game mode, its state, players, spawning and the camera.
-------------------------------------------------------------------------------

--- A pawn component: the input its player (or a script) hands it. Its fields are auto_possess, move_speed,
--- jump_speed, turn_rate (degrees per second), view_relative and jump_action.
---@class pawn: component
local pawn = {}
--- The movement input: x right (+) and left (-), y forward (+) and back (-).
---@return vec2
function pawn:move() end
---@param x vec2|number
---@param y? number
function pawn:set_move(x, y) end
--- The look input: x right (+) and left (-), y up (+) and down (-).
---@return vec2
function pawn:look() end
---@param x vec2|number
---@param y? number
function pawn:set_look(x, y) end
---@param name string
---@return boolean
function pawn:action_down(name) end
--- Whether the action was pressed during the latest fixed step.
---@param name string
---@return boolean
function pawn:action_pressed(name) end
---@param name string
---@return boolean
function pawn:action_released(name) end
---@param name string
---@param down boolean
---@param pressed? boolean
---@param released? boolean
function pawn:set_action(name, down, pressed, released) end
--- The player that possesses the pawn, or nil.
---@return player?
function pawn:player() end

--- A player of the game, numbered from 0 as input.player numbers them; an error to use once it is gone.
---@class player
---@field index integer read only
local player = {}
---@return node?
function player:pawn() end
--- Possesses a node with a pawn component; false when the game mode refuses it.
---@param pawn node
---@return boolean
function player:possess(pawn) end
function player:unpossess() end
--- Spawns the player at the point, or at the one the game mode chooses, as the prefab or the mode's pawn.
---@param point? node
---@param prefab? string
---@return node?
function player:spawn(point, prefab) end
--- The input axes and actions the player hands its pawn, by their input binding names.
---@return { move_x: string, move_y: string, look_x: string, look_y: string, actions: string[] }
function player:input() end
--- Replaces the names given (move_x, move_y, look_x, look_y, actions), keeping the others.
---@param names table
function player:set_input(names) end

--- The running game's state.
---@class game_state
---@field phase string the game's phase, as its rules name it; empty as the mode starts
---@field elapsed number read only: seconds of game time since the mode started
---@field values blackboard read only: values by key

---@class gameplay_view
---@field position vec3
---@field rotation quat
---@field field_of_view number radians
---@field near_clip number
---@field far_clip number
---@field infinite_far boolean

-- A game mode written in Lua is a script on a node with a "game_mode" component (or named by the project's
-- gameplay.game_mode); any of these hooks it defines stands in for the default rules': on_game_start(),
-- on_game_end(), choose_spawn_point(player, candidates), make_pawn(player, point, prefab),
-- can_possess(player, pawn), on_possessed(player, pawn), on_unpossessed(player, pawn) and
-- on_player_spawned(player, pawn).
gameplay = {}
---@return boolean
function gameplay.started() end
--- The node the game mode runs on, or nil for the default rules.
---@return node?
function gameplay.mode() end
---@return game_state
function gameplay.state() end
---@return integer
function gameplay.player_count() end
--- The player numbered index, from 0, or nil.
---@param index integer
---@return player?
function gameplay.player(index) end
---@return player[]
function gameplay.players() end
---@return player?
function gameplay.add_player() end
--- The player that possesses the node, or nil.
---@param pawn node
---@return player?
function gameplay.controller_of(pawn) end
--- Gives each player the pawn marked for it, then spawns the others when there is a pawn prefab.
function gameplay.start_players() end
--- The enabled spawn points, of the tag when one is given.
---@param tag? string
---@return node[]
function gameplay.spawn_points(tag) end
---@param player player
---@param point? node
---@param prefab? string
---@return node?
function gameplay.spawn(player, point, prefab) end
--- The node the game is seen through, or nil.
---@return node?
function gameplay.view_target() end
--- Shows the game through the node (nil lets the scene's cameras arbitrate again), blending over the seconds
--- (0, the default, cuts) along the easing curve ("linear", "in_out_cubic", the default, "out_back", ...).
---@param target node?
---@param seconds? number
---@param easing? string
function gameplay.set_view_target(target, seconds, easing) end
---@return boolean
function gameplay.blending() end
--- How far the blend has run, from 0 to 1, before its curve eases it; 1 when none runs.
---@return number
function gameplay.blend_progress() end
--- How far the view stands from the blend's start to its target, eased.
---@return number
function gameplay.blend_alpha() end
--- The view the gameplay camera was last given, or nil.
---@return gameplay_view?
function gameplay.view() end
--- The node of the gameplay camera, or nil before the first view target.
---@return node?
function gameplay.camera() end

-------------------------------------------------------------------------------
-- Perception.
-------------------------------------------------------------------------------

perception = {}
--- Makes a noise the perception components within radius (and their hearing range) hear at their next
--- update; source, a node or nil, does not hear it.
---@param position vec3
---@param radius number
---@param source node?
function perception.noise(position, radius, source) end
--- Draws the seers' views and hearing, in tools builds.
---@param enabled boolean
function perception.set_debug_draw(enabled) end
---@return boolean
function perception.debug_draw() end

-------------------------------------------------------------------------------
-- Smart objects.
-------------------------------------------------------------------------------

---@class smart_object_found
---@field object node the smart object
---@field slot node the slot's node: where its user stands, its forward axis the way it faces
---@field position vec3
---@field distance number

smart_objects = {}
--- The slots free to claim that offer options.action (any when nil) and carry every tag of options.tags (a table or a
--- comma-separated string), within options.radius (any distance when nil or 0) of options.position, the nearest first,
--- at most options.max of them.
---@param options {action: string?, tags: (string|string[])?, position: vec3?, radius: number?, max: integer?}
---@return smart_object_found[]
function smart_objects.find(options) end
--- Claims a slot for user (for an action it offers, when given); the claim's id, or nil when the slot is not offered.
---@param slot node
---@param user node
---@param action string?
---@return integer?
function smart_objects.claim(slot, user, action) end
--- Marks a claimed slot in use; false when the claim is not held.
---@param claim integer
---@return boolean
function smart_objects.use(claim) end
--- Releases a claim, starting its object's cooldown; false when it is not held.
---@param claim integer
---@return boolean
function smart_objects.release(claim) end
--- Releases every claim user holds; how many.
---@param user node
---@return integer
function smart_objects.release_all(user) end
--- The claim held on a slot, or nil.
---@param slot node
---@return integer?
function smart_objects.claim_on(slot) end
--- The node holding a claim, or nil.
---@param claim integer
---@return node?
function smart_objects.user(claim) end
--- Whether a slot is free to claim.
---@param slot node
---@return boolean
function smart_objects.offered(slot) end
--- Draws the slots, free and claimed, in tools builds.
---@param enabled boolean
function smart_objects.set_debug_draw(enabled) end
---@return boolean
function smart_objects.debug_draw() end

-------------------------------------------------------------------------------
-- Environment queries.
-------------------------------------------------------------------------------

---@class query_item
---@field position vec3
---@field node node?
---@field score number

ai = {}
--- Runs the environment query (a .envquery.json path or GUID) for owner, its contexts read from owner's behaviour
--- tree blackboard; callback is called with its candidates, the best first (one for a "best" query, none when it
--- finds nothing), once its tests are done over the coming frames. Dropped without a call when owner is destroyed.
--- The query's id.
---@param path string
---@param owner node
---@param callback fun(items: query_item[])
---@return integer
function ai.query(path, owner, callback) end
--- Drops a running query without calling its callback; false when it is not running.
---@param id integer
---@return boolean
function ai.cancel(id) end
--- Whether a query is still running.
---@param id integer
---@return boolean
function ai.running(id) end
--- Draws each finished query's candidates coloured by score, in tools builds.
---@param enabled boolean
function ai.set_debug_draw(enabled) end
---@return boolean
function ai.debug_draw() end

--- An option ai.score scores: its name, its weight (1 by default) and its considerations, each a table of input
--- ("blackboard", "distance", "perception" or "function"), key, range ({min, max}), invert and curve (an easing's
--- name or a list of {x, y} points), as in a utility asset's options.
---@class utility_option
---@field name string
---@field weight number?
---@field considerations table[]?

--- Scores options for owner, reading owner's behaviour tree (or else state tree) blackboard, or board when given.
--- The best option's name (nil when none scores above 0) and each option's score by name.
---@param owner node
---@param options utility_option[]
---@param board blackboard?
---@return string?
---@return table<string, number>
function ai.score(owner, options, board) end

--- Registers a utility input under name, which a consideration of input "function" reads: function(node, board)
--- returns a number (or a boolean, 1 or 0), or nil when it has none. Unregistered as the script host closes.
---@param name string
---@param fn fun(node: node, board: blackboard): number|boolean|nil
function ai.register_input(name, fn) end

--- Unregisters the utility input name; false when there is none.
---@param name string
---@return boolean
function ai.unregister_input(name) end

--- Logs text about node in the AI recorder, on the frame being recorded (tools builds). Whether a recorder took it.
---@param node node
---@param text string
---@return boolean
function ai.log(node, text) end

events = {}
--- Subscribes from a hook; the subscription belongs to that behaviour. Engine events: "quit", "app_suspended" and
--- "app_resumed" (the window hidden or minimised, game time and audio stopped, and back), "audio_unlocked" (once,
--- when the audio plays: in a browser, after the first click, key or touch), "fullscreen_changed" ({fullscreen}),
--- "pointer_lock_lost" (the user left relative mouse mode), "key_down", "key_up", "mouse_down", "mouse_up",
--- "scene_loaded", "locale_changed", "chunk_mounted", "data_layer_streamed"
--- (name, state), "music_beat" and "music_bar" (state, bar, beat (music_beat only) and the mix frame they land
--- on), "dialogue_line_started" (id, line, channel, speaker, text, duration, elapsed, relocalized),
--- "dialogue_line_finished" (id, line, channel) and "dialogue_line_interrupted" (id, line, channel and by, the
--- line that interrupted it or empty for a stop).
---@param name string
---@param listener fun(payload: any)
---@return integer id
function events.on(name, listener) end
---@param id integer
---@return boolean
function events.off(id) end
---@param name string
---@param payload? any
function events.emit(name, payload) end

--- A server on the network transport (net.host). A peer is a client's slot on it; a delivery is "reliable" (the
--- default: once, in order, up to 256 KiB) or "unreliable" (at most 1 KiB, maybe lost).
---@class net_server
local net_server = {}
---@return integer
function net_server:port() end
---@return string
function net_server:address() end
---@return boolean
function net_server:running() end
---@return integer
function net_server:connected_count() end
---@param peer integer
---@return boolean
function net_server:connected(peer) end
---@param peer integer
---@return integer
function net_server:client_id(peer) end
--- False when the payload is too large for its channel or the queue is full.
---@param peer integer
---@param data string
---@param delivery? "reliable"|"unreliable"
---@return boolean
function net_server:send(peer, data, delivery) end
---@param data string
---@param delivery? "reliable"|"unreliable"
---@return integer sent
function net_server:broadcast(data, delivery) end
---@return { peer: integer, data: string, delivery: string }?
function net_server:receive() end
--- The next client to connect or leave.
---@return { event: "connected"|"disconnected", peer: integer, id: integer }?
function net_server:poll() end
---@param peer integer
---@return table
function net_server:stats(peer) end
---@param conditions { latency_ms: number?, jitter_ms: number?, loss_percent: number?, duplicate_percent: number? }
function net_server:set_conditions(conditions) end
---@param peer integer
function net_server:disconnect(peer) end
function net_server:close() end

--- A client on the network transport (net.join).
---@class net_client
local net_client = {}
---@return "connecting"|"connected"|"failed"|"disconnected"
function net_client:status() end
---@return string
function net_client:failure() end
---@param data string
---@param delivery? "reliable"|"unreliable"
---@return boolean
function net_client:send(data, delivery) end
---@return { data: string, delivery: string }?
function net_client:receive() end
---@return table
function net_client:stats() end
---@param conditions { latency_ms: number?, jitter_ms: number?, loss_percent: number?, duplicate_percent: number? }
function net_client:set_conditions(conditions) end
function net_client:close() end

--- A scene replicated over a server or a client (net.replicate): the server sends the nodes a "replicated"
--- component marks to its clients, which make and update them; and remote calls each way.
---@class net_replicator
local net_replicator = {}
---@return boolean
function net_replicator:is_server() end
--- Whether it is open and its scene is still loaded.
---@return boolean
function net_replicator:open() end
--- Calls name on the other side about node (nil for none) with the arguments (booleans, numbers, strings,
--- vectors and quaternions, at most 16). A server calls options.to, a client id, or every client; a client calls
--- the server. Returns how many it was sent to (a client: 1 or 0).
---@param node node?
---@param name string
---@param arguments? any[]
---@param options? { delivery: "reliable"|"unreliable"?, to: integer? }
---@return integer
function net_replicator:call(node, name, arguments, options) end
--- The next remote call received: the node it is about (nil when this side has none of that id), the id of the
--- client that made it (0: the server) and its arguments.
---@return { name: string, id: integer, node: node?, arguments: any[], sender: integer, delivery: string }?
function net_replicator:receive() end
--- The node of a network id here, or nil.
---@param id integer
---@return node?
function net_replicator:node(id) end
--- A replicated node's network id; 0 until the server has given it one.
---@param node node
---@return integer
function net_replicator:id(node) end
--- Snapshots, their bytes and the largest, entries (full and deferred), nodes, rejected entries and calls; on a
--- server also the bytes a snapshot may hold (budget).
---@return table
function net_replicator:stats() end
--- The simulation predicted nodes move by, the same on both sides: fn(node, input, delta) moves the node by one
--- input (the array a client gave input) over delta seconds. nil for none.
---@param fn? fun(node: node, input: any[], delta: number)
function net_replicator:simulate(fn) end
--- A client predicts a node of "predicted" authority it owns by one input over delta seconds (at most 0.25): runs
--- it through the simulation now and sends it to the server. False for a node it does not predict.
---@param node node
---@param input any[]
---@param delta number
---@return boolean
function net_replicator:input(node, input, delta) end
--- A client: the server time it shows the nodes it interpolates at; send it with a shot for raycast_at.
---@return number
function net_replicator:view_time() end
--- A client: how far behind the newest server time it shows interpolated nodes (two snapshots and 25 ms by default).
---@param seconds number
function net_replicator:set_interpolation_delay(seconds) end
--- A server: its time, in seconds, as its snapshots carry it.
---@return number
function net_replicator:time() end
--- A server: where a node with a hit radius was at a server time within the last second.
---@param node node|integer a node or a network id
---@param time number
---@return vec3?
function net_replicator:position_at(node, time) end
--- A server: the first node with a hit radius the ray meets where the node was at time (a client's view time): the
--- lag-compensated hit test. ignore is a node not to hit (the shooter's).
---@param time number
---@param origin vec3
---@param direction vec3
---@param max_distance number
---@param ignore? node
---@return { id: integer, node: node?, point: vec3, distance: number }?
function net_replicator:raycast_at(time, origin, direction, max_distance, ignore) end
function net_replicator:close() end

--- Servers and clients made with the project's networking settings, updated every frame (with networking).
net = {}
---@param options? { address: string?, port: integer?, max_clients: integer? }
---@return net_server
function net.host(options) end
---@param address string "address:port"
---@param options? { id: integer? }
---@return net_client
function net.join(address, options) end
--- Every open server's and client's traffic, summed.
---@return { servers: integer, clients: integer, connections: integer, sent_kbps: number, received_kbps: number, rtt_ms: number, packet_loss_percent: number }
function net.totals() end
--- Replicates scene over a server or client, at options.rate_hz snapshots a second within options.bytes_per_second
--- per client (the project's networking.replication_* settings by default). One replicator per server or client.
--- A client makes the nodes the server spawned from a prefab under options.parent (the scene's root by default).
---@param endpoint net_server|net_client
---@param scene scene
---@param options? { rate_hz: number?, bytes_per_second: integer?, parent: node? }
---@return net_replicator
function net.replicate(endpoint, scene, options) end

---@class input_player
---@field index integer read only
local input_player = {}
---@param name string
---@return boolean
function input_player:action(name) end
---@param name string
---@return boolean
function input_player:pressed(name) end
---@param name string
---@return boolean
function input_player:released(name) end
---@param name string
---@return number
function input_player:axis(name) end
---@param gamepad_id integer
---@return boolean
function input_player:assign_gamepad(gamepad_id) end
function input_player:unassign_gamepad() end
---@return integer?
function input_player:gamepad_id() end
---@param name string
---@param is_axis boolean
function input_player:listen(name, is_axis) end
---@return boolean
function input_player:listening() end
function input_player:cancel_listen() end
--- Drops the player's rebinds: each action and axis goes back to the bindings every player shares.
function input_player:reset_bindings() end

---@class touch
---@field id integer the finger's id, unique while it stays down
---@field position vec2 where it is, or was lifted, in window coordinates
---@field delta vec2 how far it moved during the frame
---@field pressed boolean whether it touched down during the frame
---@field released boolean whether it was lifted during the frame
input = {}
---@param name string
---@return boolean
function input.is_action_down(name) end
--- The icon a prompt for the action shows: its binding on the device the player used last, as an icon atlas names it
--- ("key_space", "mouse_left", "xbox_south", "playstation_left_y_negative"); "" for an action with no binding. A rich
--- label's [action=name] shows it and follows the device and the bindings.
---@param name string
---@param player integer?
---@return string
function input.prompt(name, player) end
--- The device the player used last, "keyboard_mouse" or "gamepad", and its family: "xbox", "playstation",
--- "nintendo" or "gamepad".
---@param player integer?
---@return string device
---@return string family
function input.last_device(player) end
---@param name string
---@return boolean
function input.was_action_pressed(name) end
---@param name string
---@return boolean
function input.was_action_released(name) end
---@param name string
---@return number
function input.get_axis(name) end
---@return vec2
function input.mouse_position() end
---@return vec2
function input.mouse_delta() end
---@return number
function input.mouse_wheel_delta() end
--- The fingers on the window during the last frame, in the order they touched down; a lifted one is listed
--- once more, released, then gone.
---@return touch[]
function input.touches() end
--- Whether the mouse the OS makes from the first finger drives gameplay's cursor and left button.
---@return boolean
function input.touch_drives_mouse() end
---@param drives boolean
function input.set_touch_drives_mouse(drives) end
--- Registers an action for every player; settings.json's input.bindings still replaces the list.
---@param name string
---@param bindings string[] binding strings: "key:w", "mouse_button:left", "gamepad_button:south", "gamepad_axis:left_y-"
function input.bind_action(name, bindings) end
--- Registers an axis for every player; settings.json's input.bindings still replaces the list.
---@param name string
---@param bindings (string|{ [1]: string, dead_zone: number?, scale: number? })[] "gamepad_axis:right_x", "key_pair:a,d"
function input.bind_axis(name, bindings) end
--- The mouse-look scale of the settings, radians per point of cursor travel.
---@return number
function input.mouse_sensitivity() end
--- Whether the settings reverse the mouse-look pitch.
---@return boolean
function input.mouse_reversed() end
---@return integer
function input.max_players() end
---@param index integer
---@return input_player
function input.player(index) end
---@param player integer
function input.assign_keyboard(player) end
---@param player integer
function input.assign_mouse(player) end
---@return integer
function input.keyboard_player() end
---@return integer
function input.mouse_player() end
--- Writes every player's rebinds where the engine reads them back at start, those read from there whose action is
--- not bound yet among them.
---@return boolean saved
function input.save_bindings() end

--- Input pressed by a script as a player presses it: queued as the device's events, taken in the next frame's input
--- stage by the actions, the device used last, a pending listen and the UI. What a script pressed and has not let go
--- of, and the gamepads it connected, are let go of when it goes (its node destroyed, its scene unloaded) or an error
--- stops it; a document's animation handlers press as the behaviour that played the animation, and run no more once
--- it has gone or stopped, and a behaviour tree's Lua leaf presses as itself, let go of as its tree goes or it fails.
--- What a utility input, an environment query's callback, a replicator's simulation or a document's handler set
--- outside a behaviour (ui:play from a Lua leaf, say) presses is let go of only as the scripts shut down.
input.simulate = {}
--- Presses a control: a binding string naming a key, a mouse button (at the pointer's place) or a button or axis of a
--- virtual gamepad. A control let go in the frame it was pressed reaches no reader that polls whether it is down (the
--- UI's navigation among them), so let go of it a frame later.
---@param control string "key:down", "mouse_button:left", "gamepad_button:south", "gamepad_axis:left_y-"
---@param gamepad integer? the virtual gamepad of a gamepad control
---@return boolean queued false for a gamepad control without a connected virtual gamepad
function input.simulate.press(control, gamepad) end
--- Lets go of a control input.simulate.press pressed.
---@param control string
---@param gamepad integer?
---@return boolean queued
function input.simulate.release(control, gamepad) end
--- Moves an axis of a virtual gamepad, clamped to [-1, 1] (a trigger to [0, 1]); a value that is not a finite number is
--- an error.
---@param axis string "gamepad_axis:left_x"
---@param value number
---@param gamepad integer
---@return boolean queued
function input.simulate.axis(axis, value, gamepad) end
--- Types text as the keyboard or an input method commits it.
---@param text string
function input.simulate.text(text) end
--- Moves the mouse to a point of the drawable, in pixels, as ui.click takes it. Its motion reaches input.mouse_delta a
--- frame after a device's would; a value that is not a finite number is an error.
---@param x number
---@param y number
function input.simulate.mouse_move(x, y) end
--- Turns the mouse wheel at the pointer's place (positive y away from the user); it reaches input.mouse_wheel_delta a
--- frame after a device's would, and a value that is not a finite number is an error.
---@param dx number
---@param dy number
function input.simulate.wheel(dx, dy) end
--- Connects a virtual gamepad, which the first player without a pad takes.
---@param family? "xbox"|"playstation"|"nintendo"|"gamepad" "xbox" by default
---@return integer id
function input.simulate.connect_gamepad(family) end
--- Disconnects a virtual gamepad.
---@param id integer
---@return boolean
function input.simulate.disconnect_gamepad(id) end

--- The engine clock, in seconds.
---@class time
---@field delta number read only: the frame's game time, scaled
---@field unscaled_delta number read only: real time
---@field fixed_delta number read only
---@field total number read only: real time since start
---@field scale number 0 pauses, 1 is real time
---@field paused boolean
---@type time
time = {}

--- The date, time and place of the loaded scenes' time_of_day component, in UTC and degrees. While they have none, the
--- readers give nil and the setters return false; a value out of range is an error. A change turns the sun's and the
--- moon's lights in the same frame.
time_of_day = {}

---@class sky_position
---@field direction vec3 the unit vector to it: +X east, +Y north, +Z up
---@field altitude number degrees above the horizon, negative below
---@field azimuth number degrees clockwise from north: east is 90

---@class moon_position : sky_position
---@field distance number kilometres from the Earth's centre
---@field phase number of the lunar month: 0 new, 0.25 first quarter, 0.5 full, 0.75 last quarter
---@field illuminated_fraction number of the disc, 0 to 1

--- The date, "2024-06-21".
---@return string?
function time_of_day.date() end
--- Sets the date and keeps the hours.
---@param date string "2024-06-21"
---@return boolean set
function time_of_day.set_date(date) end
--- The hours since midnight, from 0 to below 24.
---@return number?
function time_of_day.hours() end
--- Sets the hours since midnight and keeps the date; 24 is the next midnight.
---@param hours number 0 to 24
---@return boolean set
function time_of_day.set_hours(hours) end
--- The seconds that pass per second of game time.
---@return number?
function time_of_day.scale() end
--- Sets how fast the time passes: 0 holds it, 1 is real time, 1440 a day a minute.
---@param scale number 0 or more
---@return boolean set
function time_of_day.set_scale(scale) end
--- The place the sky is seen from.
---@return number? latitude north positive
---@return number? longitude east positive
function time_of_day.place() end
---@param latitude number -90 to 90
---@param longitude number -180 to 180
---@return boolean set
function time_of_day.set_place(latitude, longitude) end
--- Where the sun stands.
---@return sky_position?
function time_of_day.sun() end
--- Where the moon stands, and its phase.
---@return moon_position?
function time_of_day.moon() end

---@class fog_settings
---@field mode? "linear"|"exponential"|"none" "linear" by default
---@field color? vec3 linear
---@field near? number linear fog: where it starts
---@field far? number linear fog: where it is full
---@field density? number exponential fog
---@field height_density? number
---@field height_falloff? number
---@field reference_height? number

---@class sky_settings
---@field horizon? vec3
---@field zenith? vec3
---@field ground? vec3
---@field zenith_exponent? number
---@field ground_exponent? number
---@field sun_direction? vec3 toward the sun
---@field sun_color? vec3
---@field sun_sharpness? number
---@field sun_intensity? number
---@field glow_sharpness? number
---@field glow_intensity? number
---@field face_size? integer texels along a cube face's edge, 256 by default

--- A physically based atmosphere; every field left out keeps the Earth's.
---@class atmosphere_settings
---@field aerial_perspective? boolean whether the scene is seen through the air in front of it, true by default
---@field aerial_perspective_distance? number kilometres the finely sliced part of that air reaches, 64 by default
---@field planet_radius? number kilometres
---@field atmosphere_height? number kilometres above the ground
---@field rayleigh_scattering? vec3 per kilometre
---@field rayleigh_scale_height? number kilometres
---@field mie_scattering? number per kilometre
---@field mie_absorption? number per kilometre
---@field mie_scale_height? number kilometres
---@field mie_anisotropy? number from 0 toward 1
---@field ozone_absorption? vec3 per kilometre
---@field ozone_center? number kilometres
---@field ozone_width? number kilometres
---@field ground_albedo? vec3
---@field ground_height? number the world height of the ground, metres
---@field sun_angular_radius? number radians
---@field sun_disk_intensity? number the disk's share of its physical radiance
---@field environment_size? integer texels along the environment's cube face, 32 by default
---@field environment_update_angle? number radians the sun moves before the environment is built again

--- A layer of volumetric clouds; every field left out keeps the default.
---@class cloud_settings
---@field bottom? number the layer's base above the ground, metres
---@field thickness? number metres
---@field coverage? number from 0 (clear) to 1 (overcast)
---@field density? number extinction per metre at full density
---@field shape_scale? number metres per tile of the shape noise
---@field detail_scale? number metres per tile of the detail noise
---@field weather_scale? number metres per tile of the weather map
---@field detail_strength? number how deep the detail erodes the edges, from 0 to 1
---@field wind? vec2 metres per second along world X and Y, while the scene has no wind of its own (the wind table)
---@field forward_scattering? number the forward lobe's anisotropy
---@field back_scattering? number the backward lobe's anisotropy
---@field back_weight? number the backward lobe's share, from 0 to 1
---@field ambient_strength? number the sky light's strength on the clouds
---@field fade_distance? number metres over which far clouds fade into the sky
---@field max_distance? number metres along a view ray the layer is marched
---@field steps? integer the steps of a view ray's march, from 8 to 128
---@field light_steps? integer the steps toward the sun from each, from 1 to 16

--- The scenes' wind.
---@class wind_settings
---@field direction? vec2 the way it blows towards, along world X and Y, of any length but 0
---@field speed? number metres per second 10 metres above the ground
---@field gust_strength? number the share of the speed the gusts add and take, from 0 (steady) to 1
---@field gust_size? number metres from one gust to the next, at least 1
---@field gust_turn? number degrees the gusts turn it to either side at most
---@field height_exponent? number how fast the speed grows with height: 0 not at all, 0.14 over open land
---@field ground_height? number the world height of the ground, metres
---@field seed? integer which gusts blow

wind = {}
--- The wind's velocity at the world point, in metres per second; vec3(0, 0, 0) without a wind.
---@param position vec3
---@param time? number seconds of the simulation's clock (wind.time()); now by default
---@return vec3
function wind.at(position, time) end
--- How strongly the wind blows at the world point, from 0 (calm) to 1 (20 metres per second or faster).
---@param position vec3
---@return number
function wind.level(position) end
--- Blows by the settings from now on, in place of the scenes' "wind" component; one left out keeps what the wind has
--- now. The gusts go on from where they are, so it may be called every frame to turn or freshen the wind smoothly.
---@param settings wind_settings
function wind.set(settings) end
--- Gives the wind back to the scenes' "wind" component; none without one.
function wind.clear() end
--- Whether there is a wind.
---@return boolean
function wind.active() end
--- The simulation's clock the wind is read at, in seconds.
---@return number
function wind.time() end
--- The settings the wind blows by, or nil without one.
---@return wind_settings?
function wind.settings() end

--- An image-based-lighting environment and sky background.
---@class environment

--- What the graphics device renders on.
---@class device_info
---@field backend string "vulkan", "d3d12" or "metal"
---@field software boolean a software rasterizer (WARP, lavapipe) on the CPU rather than a GPU
---@field validation boolean the API's validation checks every call (the D3D12 debug layer, Vulkan's validation layer, Metal's API validation)

--- A texture a camera renders into and a material samples; each holder keeps it alive.
---@class render_texture
---@field width integer read only
---@field height integer read only

render = {}
--- A render texture of width by height pixels, for a camera's target and a material's map.
---@param width integer
---@param height integer
---@return render_texture
function render.create_texture(width, height) end
--- Sets the scene-wide distance fog; nil turns it off.
---@param settings fog_settings?
function render.set_fog(settings) end
--- Draws the sky through a physically based atmosphere lit by the first directional light, which it colours, and
--- lights the ambient from it; nil turns it off.
---@param settings atmosphere_settings?
function render.set_atmosphere(settings) end
--- Draws a layer of volumetric clouds over the sky, lit by the atmosphere's sun and sky, or by the first directional
--- light and the ambient without one; nil turns it off.
---@param settings cloud_settings?
function render.set_clouds(settings) end
--- Builds an environment from the engine's procedural sky.
---@param settings? sky_settings
---@return environment
function render.create_sky(settings) end
--- Makes the environment the scene's background and lit materials' ambient; nil clears it.
---@param environment environment?
function render.set_environment(environment) end
--- What the graphics device renders on, or nil while the engine does not render.
---@return device_info?
function render.device() end

engine = {}
--- Asks the engine to quit, as closing the window does; the frame loop ends after the frame.
function engine.quit() end
--- One of the engine's own environment variables (named ALPHAENGINE_...), or nil when it is unset or empty.
---@param name string
---@return string?
function engine.environment(name) end

window = {}
--- Whether the window is fullscreen.
---@return boolean
function window.fullscreen() end
--- Enters or leaves fullscreen; a browser enters it only from a click or key, so asked for elsewhere it enters at the
--- next one. "fullscreen_changed" reports each change.
---@param fullscreen boolean
function window.set_fullscreen(fullscreen) end
--- Whether relative mouse mode (the pointer lock, in a browser) is on.
---@return boolean
function window.relative_mouse() end
--- Turns relative mouse mode on or off; "pointer_lock_lost" reports the user leaving it.
---@param relative boolean
function window.set_relative_mouse(relative) end

log = {}
---@param ... any
function log.info(...) end
---@param ... any
function log.warn(...) end
---@param ... any
function log.error(...) end

-------------------------------------------------------------------------------
-- A script returns its class: a table with any of these hooks.
-------------------------------------------------------------------------------

---@class behaviour
---@field node node the node the behaviour is attached to
---@field properties? table defaults of the properties a scene file saves
---@field on_start? fun(self: behaviour)
---@field on_enable? fun(self: behaviour)
---@field on_disable? fun(self: behaviour)
---@field on_fixed_update? fun(self: behaviour, dt: number)
---@field on_update? fun(self: behaviour, dt: number)
---@field on_destroy? fun(self: behaviour)
---@field on_collision_enter? fun(self: behaviour, other: node, point: vec3, normal: vec3, impulse: number)
---@field on_collision_stay? fun(self: behaviour, other: node, point: vec3, normal: vec3, impulse: number)
---@field on_collision_exit? fun(self: behaviour, other: node, point: vec3, normal: vec3, impulse: number)
---@field on_trigger_enter? fun(self: behaviour, other: node)
---@field on_trigger_exit? fun(self: behaviour, other: node)
---@field on_animation_state? fun(self: behaviour, layer: string, state: string, previous: string) the node's animator graph took a transition
---@field on_animation_event? fun(self: behaviour, name: string, data: string?, weight: number, clip: string) a clip of the node's animator crossed an event
---@field on_smart_object_use? fun(self: behaviour, kind: string, user: node?, slot: node?, action: string?) a slot of the node's smart object was "claimed", "used" or "released"
---@field on_save? fun(self: behaviour): any state a save game keeps (plain data, math values and tables of them)
---@field on_load? fun(self: behaviour, state: any, game_version: integer) after on_start, with what on_save returned
