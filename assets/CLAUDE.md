# `assets`

This file holds the detail of the `assets` module; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

The CPU asset module (namespace `assets`): decoders and importers that turn files, read through `core::vfs`, into plain data, with no dependency on the renderer, the GPU device or `runtime`.

It holds:

- `image` (RGBA8 pixels, decoded by stb_image), `color` and `color_space` (the colour space an image was authored in);
- `sdf_font` (a TrueType face, kept parsed by stb_truetype and HarfBuzz, that rasterizes any glyph it has, by codepoint or by glyph index, as a single-channel signed distance field on demand,
  with its metrics, kerning and vertical metrics at one base size, and shapes a run of text of one direction and script with HarfBuzz);
- text shaping (`text_shaping.hpp`: `shape_text` decodes UTF-8, splits it into lines, orders each line's runs by a subset of the Unicode bidirectional algorithm (`bidi_levels`,
  `visual_runs`: implicit levels, no explicit embeddings), gives each codepoint the first face of a fallback chain that has it, keeping marks, spaces and punctuation with their neighbours,
  and shapes each piece with its face, so Arabic joins and reads right to left and Japanese comes from a fallback face;
  the fixtures' Noto subsets in `tests/fixtures/fonts/` are what its tests shape) and `glyph_cache` (`glyph_cache.hpp`: single-channel glyph bitmaps, keyed by glyph index,
  shelf-packed on first use into square atlas pages, added as they fill up to a limit and never evicted, with the rect of each page written since the last upload);
- `read_ktx2_layout` (`ktx2_layout.hpp`: where each mip level of a KTX2 file lies, from its header and level index alone, and whether it can stream level by level
  — a plain RGBA8 2D texture with no supercompression, its levels smallest first and back to back, as the cook writes them);
- the tiled layout of a virtual texture (`virtual_texture.hpp`: every mip level of an image over a square extent cut into pages of `page_size` texels with a border copied from their neighbours,
  in a `.vtex` file whose header alone says where each page lies, so one range read fetches it;
  the cook writes a texture whose meta sets `virtual` in that form, `cooked/<guid>.vtex`, of the meta's `page_size` and `page_border`);
- `decode_texture_file` / `decode_texture_bytes` / `decode_ktx2` (`texture_decode.hpp`, the second for a file already read into memory: PNG / JPEG through stb_image, KTX2 through libktx,
  Basis Universal transcoded to the best family in a `compressed_format_support` the caller captured from the device);
- the vertex structs and `vertex_format` (`vertex.hpp`),
  `mesh_data` (layout-agnostic interleaved vertex bytes, indices and object-space bounds, with optional levels of detail, morph targets and lightmap UVs) and `generate_tangents`;
- mesh distance fields (`mesh_distance_field.hpp`: the signed distance from the surface of a mesh's full level at each sample of a grid of cubic voxels over its bounds and a band around them,
  at a texel density capped per axis, measured to the nearest triangle through the triangles' hierarchy (`nearest_bvh`) and signed by the ray parity of three rays (`count_bvh_crossings`),
  kept as bricks of 8³ samples that share their border samples, a brick the surface passes near holding its samples quantised to 8 bits over the band and every other one a single value;
  the triangles are put in one order first, so the same surface gives the same field whatever the order of its indices;
  `mesh_data::distance_field`, which the cook builds for every model primitive at its meta's `distance_field_density` unless its meta sets `distance_field` to false, and the cooked model carries);
- surface cards (`surface_cards.hpp`: the views of a mesh's full level from the faces of its bounds that dynamic global illumination keeps its surface cache in, each face that is not degenerate and whose grid of rays through the bounds meets the mesh often enough keeping a card sized by the face at a texel density, clamped per side;
  `mesh_data::surface_cards`, which the cook places for every model primitive at its meta's `surface_card_density` unless its meta sets `surface_cards` to false, and the cooked model carries);
- the procedural mesh generators (`mesh_generators.hpp`, namespace `assets::mesh_generators`: one parameter struct per primitive shape — `box`, `capsule`, `circle`, `cubed_sphere`,
  `cylinder` (and `cone()`), `plane`, `polyhedron` (and the four platonic solids), `ring`, `sphere`, `torus`
  — that `generate` turns into `mesh_data` and `cache_key` into the structural key an asset cache holds it under, and `generate_from_cache_key` back into the geometry such a key names);
- behaviour tree assets (`behavior_tree.hpp`: `assets::behavior_tree`, a tree of composites, decorators and leaves that name registered or Lua tasks and conditions with arguments,
  and its blackboard's defaults, read from a `.btree.json` file by `parse_behavior_tree`,
  which the asset database claims for the `behavior_tree` importer and the cook checks and copies; the runtime is `runtime/ai/`);
- state tree assets (`state_tree.hpp`: `assets::state_tree`, a hierarchy of states, each with its enter conditions, its tasks and its transitions on success, failure, a condition, an event or a delay,
  the evaluators that fill the blackboard and its defaults, the leaves those of behaviour trees, read from a `.statetree.json` file by `parse_state_tree`,
  which the asset database claims for the `state_tree` importer and the cook checks and copies; the runtime is `runtime/ai/state_tree.hpp`);
- utility scoring (`utility.hpp`: `assets::utility_option`, an option's weight and considerations, each an input normalised over a range and mapped through a response curve, an easing or a keyed curve,
  read from the `utility` object of a behaviour tree's node or a state tree's state (`utility_json.hpp`), and `combine_utility_scores`, how their answers make the option's score; the runtime is `runtime/ai/utility.hpp`);
- utility assets (`utility_asset.hpp`: a set of options, each an action leaf scored by considerations, read from a `.utility.json` file by `parse_utility_asset` as the behaviour tree that runs it,
  a `utility_selector` over the actions, which the asset database claims for the `behavior_tree` importer and the cook checks and copies);
- environment query assets (`env_query.hpp`: `assets::env_query`, a generator of candidate points or nodes around a context and the tests that filter and score them,
  read from a `.envquery.json` file by `parse_env_query`, which the asset database claims for the `env_query` importer and the cook checks and copies; the runtime is `runtime/ai/env_query.hpp`);
- motion databases (`motion_database.hpp`: a `.motiondb.json` source, which the asset database claims for the `motion_database` importer, names a model, its clips with their tags and the features to match
  — bone positions and velocities in the character's frame, the root's future positions and facings —
  and `build_motion_database` samples them at its rate into a table of every frame's features, normalised per feature and weighted, mirrored when asked through the humanoid rig's counterpart bones,
  with each run of frames' bounding box, so `search_motion_database` skips whole runs a query cannot improve on and finds the frame `scan_motion_database` does;
  the cook builds the table through the derived data cache as `cooked/<guid>.amdb`, which `read_motion_database` reads);
- animation textures (`animation_texture.hpp`: a `.animtex.json` source, which the asset database claims for the `animation_texture` importer, names a skinned model, the node drawing its mesh, its clips and a frame rate,
  and `bake_animation_texture` samples each clip at that rate into a texture a vertex stage reads, a row a frame: the mesh's joint palette as the CPU animator gives it (a palette texture) or, for a small mesh, every vertex skinned by it (a vertex texture),
  with each clip's bounds, or `in_place`, the skin's root joint held on the spot without its clip's drift across the ground, for a crowd whose code moves its copies;
  `sample_animation_palette` and `sample_animation_vertex` are the CPU twins of the vertex stage's lookup;
  the cook bakes it through the derived data cache as `cooked/<guid>.aanimtex`, a vertex texture's vertices in the order the cooked model draws them, which `read_animation_texture` reads, `runtime::animation::load_animation_texture` loads either form and `rendering_engine::asset_cache::load_animation_texture` uploads it as an RGBA32F texture, which GPU-animated instances are posed from, `rendering_engine/animated_instances.hpp`);
- sequences (`sequence.hpp`: `assets::sequence`, a cutscene's timeline of a length and tracks of keys bound to nodes by name — transforms interpolated linearly or eased, camera cuts,
  shown and hidden nodes, animation clips, sounds, dialogue lines (`dialogue.hpp`) and events — read from a `.sequence.json` file by `parse_sequence`,
  which the asset database claims for the `sequence` importer and the cook checks and copies, with `sample_sequence_transform`, `sequence_key_at` and `sequence_keys_between` to pose and fire it;
  the player is `runtime/components/sequence_player_component.hpp`));
- sound containers (`sound_container.hpp`: `assets::sound_container`, a sound as a tree whose leaves are clips, by path or GUID, and whose nodes play one child at random
  (by weight, never one of the last few, or shuffled), the next in a sequence or every one chained with gaps, the one a switch's value names, or all of them blended by a parameter's ranges (`sound_blend_gain`),
  any node varying a play's gain, pitch and start offset within ranges with a delay, a priority and a concurrency group,
  read from a `.sound.json` file by `parse_sound_container` and written back by `write_sound_container`, which the asset database claims for the `sound` importer and the cook checks and copies;
  the player is `runtime/sound_player.hpp`);
- interactive music (`music.hpp`: `assets::music`, a tempo and a time signature, segments of stems played in lock step with a pickup before their first downbeat, each stem following a parameter's range,
  states that play their segments in turn, transitions between them on the next beat, the next bar or the end of the playing segment with fades and an optional segment between, and stingers,
  read from a `.music.json` file by `parse_music`, which the asset database claims for the `music` importer and the cook checks and copies,
  with `next_music_boundary`, where a change lands on the grid;
  the player is `runtime/music_player.hpp`);
- audio graphs (`audio_graph.hpp`, with the engine's audio only: `assets::audio_graph`, a procedural sound as nodes — parameters, triggers, clip players, oscillators, noise, envelopes, filters, delays, gains, mixes, math, random values and timers — each input a constant or another node's output, with one mono or stereo output,
  read from a `.audiograph.json` file by `parse_audio_graph`, which the asset database claims for the `audio_graph` importer and the cook compiles to check and copies;
  `compile_audio_graph` orders its nodes by their connections into the program a voice runs, `core/audio/audio_graph_voice.hpp`, refusing a cycle that passes through no delay and naming the node at fault;
  the runtime loads it through `runtime::sound_player::load_graph`);
- dialogue (`dialogue.hpp`: `assets::dialogue`, spoken lines, each an id, a speaker's and a text's string-table keys, a channel, a priority, whether it may be dropped and the pattern of its audio's path,
  `{locale}` and `{id}` replaced and looked for in the locale shown, the locales it falls back to and the default's (`dialogue_audio_candidates`), a silent line lasting its duration or its text's time (`dialogue_text_seconds`),
  read from a `.dialogue.json` file by `parse_dialogue`, which the asset database claims for the `dialogue` importer and the cook checks and copies;
  the player is `runtime/dialogue.hpp`);
- face rigs (`face_rig.hpp`: the 52 shapes of ARKit's blend shapes, `face_shape`, and one model's `face_map`, each shape's morph target by name and its jaw and eye joints with their axes and angles,
  read from its meta's `animation.face` (`model_animation.hpp`, `apply_face_rig`) and carried by the cooked model, and `resolve_face_targets`, the target each shape is on one mesh, by the map's name, else by ARKit's)
  and face assets (`face_asset.hpp`: a face's expressions, each a set of weights over the shapes, read from a `.face.json` file by `parse_face_asset`,
  which the asset database claims for the `face` importer and the cook checks and copies; the runtime is `runtime/animation/face.hpp`);
- visemes (`visemes.hpp`: the 15 mouth shapes of speech, `viseme`, each a pose over the face rig, `default_viseme_pose` unless a face asset's `visemes` gives one, the 39 phonemes of ARPAbet and the viseme each shows,
  and English text read as phonemes, `word_phonemes`, by letter-to-sound rules in the manner of the Naval Research Laboratory's and a pronunciation list of the words they read wrongly)
  and viseme tracks (`viseme_track.hpp`: a spoken line's visemes timed to its audio, made by `make_viseme_track` from the audio and its transcript, the speech found by energy and a fricative's zero crossings, `find_speech_segments`, and the words spread over it by their phonemes' ordinary lengths, `align_visemes`,
  kept in a `.visemes.json` file at the audio's path with its extension replaced, which the asset database claims for the `visemes` importer and the cook writes for each dialogue line's audio and transcript or checks and copies);
- physics material assets (`physics_material.hpp`, with the engine's physics only: `assets::physics_material`, a surface's friction and restitution and how each combines with another surface's,
  `physics_combine`, read from a `.physmat.json` file by `parse_physics_material`, which the asset database claims for the `physics_material` importer and the cook checks and copies,
  and `combine_physics_values`, the combination itself);
- ragdoll assets (`ragdoll.hpp`, with the engine's physics only: `assets::ragdoll`, the physics asset of a skeleton — a body per named joint, a capsule along its bone, a sphere or a box, with its mass,
  and the cone or hinge joint, with its limits, that ties it to the nearest ancestor joint's body — what its parts share (friction, damping, joint friction, the model's forward and up axes),
  its profiles for physical animation (each part's or region's mode, motor strength and damping and blend) and its balance (the feet, the margin and tilt it falls past, how it rests and gets up),
  read from a `.ragdoll.json` file by `parse_ragdoll`,
  which the asset database claims for the `ragdoll` importer and the cook checks and copies;
  `runtime/physics/ragdoll.hpp` builds it against a skeleton);
  pre-fractured meshes (`fracture.hpp`: a `.fracture.json` file naming a procedural mesh's key, a number of pieces and a seed, which the asset database claims for the `fracture` importer;
  `fracture_mesh` cuts the convex volume behind the shape's triangles into the Voronoi cells of sites scattered by the seed, each a convex piece with its centre of mass, its faces,
  the cut ones marked inside, and its hull, the same on every platform;
  the cook writes the pieces as `cooked/<guid>.afrac`, which `read_cooked_fracture` reads, so cooked content breaks without fracturing;
  `runtime/components/destructible_component.hpp` breaks a node into them);
- IES light profiles (`ies_profile.hpp`: an IESNA LM-63 file of type C photometry, its tilt table skipped, which the asset database claims (`.ies`) for the `ies_profile` importer;
  `ies_profile::candela_at` expands the symmetry the file's horizontal angles state and interpolates between its angles,
  `bake_ies_table` samples it on a grid of 64 horizontal by 128 vertical angles over its peak, `sample_ies_table` is the CPU twin of the shader's bilinear lookup and `ies_angles` maps a direction to the angles in a light's frame;
  the cook writes the table as `cooked/<guid>.aies`, which `read_cooked_ies_table` reads, and `runtime::load_ies_profile` loads either form);
- sparse volumes (`volume_grid.hpp`: the grids of a NanoVDB file, `.nvdb`, which the asset database claims for the `volume` importer and the cook checks and ships as it is; `read_volume` reads an uncompressed file of NanoVDB's major version 32 and grids of 32-bit floats, refusing any other with the reason (an OpenVDB `.vdb` file is converted with NanoVDB's `nanovdb_convert`),
  each grid's buffer kept as NanoVDB wrote it, in 32-bit words, which PNanoVDB (`vendor/pnanovdb/`, Apache-2.0) reads on the CPU here and in the shaders alike;
  `volume_value` reads a voxel and `sample_volume_index` and `sample_volume_world` blend the eight around a point trilinearly, the CPU twins of the shaders' sampling);
- strands (`strands.hpp`: strand hair and fur as runs of points from root to tip with a radius per point, each root bound to a triangle of the mesh it grows from by the triangle and its barycentrics, `bind_strand_roots`;
  the guides simulated in the render strands' place, picked over the roots by farthest-point sampling, each strand weighted by its three nearest, `make_strand_asset`;
  the glTF importer reads a mesh's LINES and LINE_STRIP primitives as its `gltf_strands`, bound to the first of its TRIANGLES primitives it imports, a LINES primitive's segments chained by shared index and a `_RADIUS` attribute giving the radii, and the cooked model carries them, bound again to that primitive once the cook has reordered its triangles;
  a groom, a `.groom.json` file of the `groom` importer, which the cook checks and copies, read by `parse_groom`, grows strands over a scalp's triangles by area with a length, a density, a comb, clumps and a curl, all drawn from its seed, `grow_groom`);
- material graphs (`material_graph.hpp`: a lit material as nodes — the fragment's inputs, constants, parameters, textures, math and keyword switches
  — read from a `.matgraph.json` file under a content root's `shaders/`, which the asset database claims for the `material_graph` importer and the cook checks and copies;
  `generate_material_graph` checks the graph and writes the HLSL of its material template and its declarations,
  which the shader library serves as the shader `<path>.matgraph.hlsl` and the renderer's material library registers a template over;
  a graph of the `light_function` domain shapes a light instead, its `light` output multiplying the light's colour over the light's space, drawn into a layer of the renderer's light-function atlas, `rendering_engine/lighting/light_functions.hpp`);
- visual scripts (`visual_script.hpp`: a node behaviour as a graph of events, flow and data, read from a `.vscript.json` file,
  which the asset database claims for the `visual_script` importer and the cook checks and copies;
  `generate_visual_script` checks the graph, naming the node or variable at fault,
  and writes the Lua of a script whose properties are its variables and which records the step at which each node last ran, which the script host loads in its place,
  and `visual_script_node_types` lists every node type with its fields, inputs and outputs for a tool);
- icon atlases (`icon_atlas.hpp`: a texture and the named rects of it that a rich label draws inline, read from a `.icons.json` file by `parse_icon_atlas`, which the asset database claims for the `icon_atlas` importer and the cook copies with the texture it names);
- `cache_key_number` (`cache_key.hpp`, the locale-independent text of a number in such a key);
- `encode_png_rgba8` (`png_encode.hpp`, a dependency-free PNG encoder whose output is identical for identical pixels, which the engine's `--screenshot` uses);
- the asset database (`asset_database.hpp`: `assets::asset_database` scans a content root and keeps a GUID for every file an importer claims by extension in a `<file>.meta` JSON sidecar — GUID,
  importer, import settings and the hash of the file's bytes — creating missing metas, giving a copy that came with its meta a new GUID,
  and moving an orphaned meta beside a meta-less file with the same hash, so a rename or move keeps the GUID, and remembering the paths its assets had at earlier scans,
  so `guid_of` still answers a renamed asset's GUID for its old path and a live reference made before the rename saves with it;
  `set_import_settings` rewrites an asset's import settings in its meta;
  a frozen database (`set_frozen`) writes nothing and its scan lists every meta a writable scan would write or rewrite, which a frozen cook fails on;
  a read-only database, the shipped builds', writes nothing;
  a database of cooked content reads its manifest through the content root's mount in the VFS where the engine gives it one (`set_root_mount`), so an archive with no local file, the web build's, lists its assets;
  `add_root` adds another root, the engine's built-in content, whose assets it lists under their `engine:/` paths with GUIDs unique across the roots; the file comment has the format and the rules);
- string tables (`string_table.hpp`: one locale's text by key, read from a `.strings.json` source, whose nested keys flatten with dots, or from the cooked binary form the cook writes,
  and `normalize_locale` / `parent_locale`, how the engine compares locales and falls back from one to another);
- streamed worlds (`world_layout.hpp`: a `.world.json` file, which the asset database claims for the `world` importer and the cook checks and copies, holding a world's persistent level,
  how it streams — the unload margin, the default cell limit and main-thread budget and the camera as a source — its grids, each a name, the size of the cells it was cut into, the ranges its cells load and activate at around a source and its own cell limit and budget
  (`world_grid`, `resolved_grids`; a world of version 1 has one, `main`), and its cells, each a name, its grid,
  a scene file by GUID or path and the box it covers in doubles, read by `parse_world_layout` and written, as version 2, by `to_json`, which `runtime::world_streamer` streams,
  its data layers (`world_data_layer`: a name, the state it starts in, `unloaded`, `loaded` or `activated`, and whether it is for editing alone, which the cook drops with its parts, `strip_editor_only_layers`) and each cell's parts, a scene file per set of layers its objects belong to (`world_cell_part`; a cell of parts alone names no scene of its own),
  a world edited as one naming its `objects`, a split scene whose objects `world_partition.hpp` sorts into the cells of the grids their roots' `world_object` component names (or the persistent level) by the centre of what they draw, an object of data layers into its cell's part of that set, `<cell>__<layers>.scene.json` (`partition_world`; `partition_world_file` writes the cells as split scenes in `<world>.cells/` and the world with them, what an editor's save and Lua's `world.partition` run; the cook partitions it again into `<world>.partition/`; `read_world_object_cells` reads back which objects each cell of a partitioned world holds, by GUID),
  a cell's `hlod` and the world's `hlod_distance` naming the simplified stand-in it draws for the cell from afar) and world cell HLODs (`hlod_build.hpp`: `build_cell_hlod` merges the static meshes of a cell's scene file in world space into one mesh (`collect_hlod_inputs` finds them, a mesh component's `hlod`, `hlod_inclusion.hpp`, taking a mesh in or leaving it out; with a file loader also the meshes of its prefab instances, placed and overridden as the runtime instantiates them, its terrains' heightfields and its foliage trees as crossed cards),
  rebuilt from their references — a procedural shape's key, a glTF primitive — and simplified through meshoptimizer, with one colour,
  the materials' base colours times their albedo maps' means by triangles,
  or, `build_textured_cell_hlod`, unwrapped with xatlas and given textures baked on the CPU from the surface of the merged meshes nearest each texel: its base colour (the material's factor times its albedo map, a terrain's layers blended by its splat map), its normal in the HLOD's tangent frame and its roughness and metalness, `hlod_textures`;
  `build_parent_hlod` builds an HLOD a level up from those it covers, baked through their textures;
  the cook gives each cell of a world with an HLOD distance one, and each square of 2^level x 2^level cells of a grid one per level of its `hlod_levels` (listed as its `hlod_nodes`), a cooked model the manifest lists for `<world>.hlod/<guid>.glb`, its textures as KTX2 files the manifest lists for `<world>.hlod/<guid>.<kind>.png` and a scene drawing it with a standard material of them,
  `<world>.hlod/<guid>.scene.json`, which the cooked world names, the GUID made from the world's and the cell's names, built again only when what it is built from changed: through the cook's derived data cache, which keeps the files each cell's build read and the files it gave, and each coarser HLOD by the files of those it covers, `cook_report::hlods_reused`);
- split scene files (`scene_objects.hpp`: a scene file of the split form and its object files, one per top-level node, `<scene>.objects/<guid>.object.json`, which no importer claims,
  so they get no meta; `join_scene_objects` joins them into the whole form, by their orders and GUIDs, and `read_scene_source` reads a native scene file of either form as one document,
  which the cook ships in place of a split scene and scans for the engine assets it names);
- the engine's built-in content (`engine_content.hpp`: the `engine_content/` directory of the engine's tree, staged beside an installed executable, which `find_engine_content` finds,
  read as `engine:/<path>`, and `default_font_path`, the font a label that names none draws with);
- content chunks (`content_chunks.hpp`: the parts a project's `chunks` name besides the base, each requiring others and shipping or not, the rules that claim assets — by directory, by a meta's `labels`, by what a chunk's scenes reach — `assign_chunks`,
  and `check_chunk_references`, which names each reference into a chunk the referencing asset's chunk does not require; the cook writes each chunk's assets into `content.<chunk>` beside the content root, or `content.<chunk>.apak`, `chunk_root`, each with its own manifest, `cook_options::chunks`);
- the release manifest (`release_manifest.hpp`: what a cook released, the project's `content_version` and every file of each chunk's content root with its size and SHA-256, `release_manifest.json` beside the cook's output, which a content patch is cooked against: `alpha_cook --patch-against`, `cook_options::patch_against`, an archive per chunk, `patch_archive_name`, of the files added or changed, the chunk's asset manifest with a `patch` object naming the version it makes and the one it applies to, `read_content_patch_info`, and the files removed as removed paths);
- content patches as a game finds them (`content_patches.hpp`: the patches beside a cooked content root, `<stem>.patch.<version>.apak`, chained from the version the root's manifest names, `manifest_content_version`, each applying to the one before, `chain_content_patches`, the rest refused with the reason;
  `asset_database::set_manifest_source` reads the top one's manifest in place of the root's);
- the derived data cache (`derived_data_cache.hpp`: what a processor made, by the SHA-256 of its name, its version and every input, `derived_data_key`,
  in a local store kept under a size limit by trimming the entries used longest ago and an optional shared folder read on a local miss and written after a processor runs,
  each entry checked against its own digest as it is read; the cook takes every processed asset's output from it, `cook_options::cache`, and counts hits and misses,
  its shared store a folder or a team's server, `alpha_ddc_server`, reached over HTTP with a bearer token (`ddc_http.hpp`: the client, `http_ddc_remote`, and the server, `ddc_http_server`, built into the build tools alone, never into the engine),
  and a tools build keeps in it its compiled shader binaries, `runtime/shader_binary_cache.hpp`, its loose glTF imports, `rendering_engine::import_loose_gltf`, and its navigation tiles by signature, `engine::derived_data`; `add_gltf_files` keys a model with the files it reads);
- the cook step (`cook.hpp`: `cook_content` / `cook_project`, which the `alpha_cook` tool, `cook_main.cpp`, runs; each asset a unit of its own, `cook_options::jobs` at once, and those another machine can make, `remote_cook_unit`, handed first to a `cook_distributor`, `alpha_cook --coordinator`'s client of a build coordinator, `build_coordinator.hpp`, whose workers make them into the derived data cache with `cook_into_cache`) that writes a project's content as a shipped build loads it —
  - each texture as KTX2 through `encode_ktx2_rgba8` (`ktx2_writer.hpp`: RGBA8 in the meta's colour space, with its mip chain),
  - each string table in its cooked form (`cooked/<guid>.astr`),
  - each glTF model as a cooked model (`cooked_model.hpp`: the imported document in the engine's own binary format, read back by `read_cooked_model` with the same keys),
    its primitives reordered for the vertex cache,
    overdraw and vertex fetch and given levels of detail (`mesh_optimize.hpp`, through meshoptimizer: the morph targets moved with the vertices,
    each level simplified to half the one before (geometry with morph targets gets no coarser level, since simplification cannot follow them) while its error stays under a fraction of the mesh's extent,
    appended to the indices as a `mesh_lod` with its object-space error, `mesh_data::lods`, and its full level cut into clusters of at most 124 triangles over 64 vertices, meshoptimizer's meshlets,
    its triangles reordered so each cluster is a run of its indices, each with its box, bounding sphere and backface cone, `mesh_data::clusters`, for rigid geometry of 512 triangles or more,
    unless the meta sets `clusters` to false,
    with their level-of-detail hierarchy over them (`cluster_hierarchy.hpp`: groups of clusters that share vertices, meshoptimizer's partitioner, each simplified to half its triangles with its border locked and cut into new clusters, level after level until one group is left, the indices of each coarser cluster appended,
    every cluster with its own and its parent group's error and sphere, so errors grow and spheres nest up the hierarchy and a renderer that draws a cluster when its own error is small enough and its parent's is not draws one closed surface, `mesh_data::cluster_hierarchy`,
    for geometry of 16 clusters or more, unless the meta sets `cluster_lods` to false; the asset cache gives loose glTF models and procedural meshes the same),
    the hierarchy cut into pages a renderer streams (`cluster_pages.hpp`: the clusters that share a parent form a group, whose parents are the groups holding the clusters simplified from it, packed whole into pages coarsest first so a page depends only on pages before it,
    each page's payload its clusters' geometry words, in the form a mesh shader draws, and its vertex records, `mesh_data::cluster_pages`, unless the meta sets `cluster_pages` to false;
    the cooked model holds the payloads in a page section after its document, which `read_cooked_model` leaves in the file, so a renderer reads each page as a range))
    and, for a model whose meta sets `lightmap`,
    given lightmap UVs first (`lightmap_uv.hpp`, through xatlas: the glTF's `TEXCOORD_1` when it has one inside [0, 1], else charts cut, flattened and packed into the unit square for a lightmap of about the meta's `lightmap_resolution`,
    the vertices on their seams split and the morph targets with them, the same every time, in `mesh_data::lightmap_uvs`, a stream beside the vertex records that the optimiser moves with them and every level of detail shares),
    its animations given the events its meta lists (`model_animation.hpp`: `animation.events`, by animation name, which a tools build's loose import applies as well),
    its humanoid rig the meta maps (`animation.humanoid`: each bone of the humanoid rig, `humanoid_rig.hpp`, named by the node it is, resolved to the document's nodes as `gltf_document::humanoid` by `apply_humanoid_rig`, a tools build's loose import as well, and carried by the cooked model, so the model's skeleton knows its hips, legs and feet for retargeting, `runtime/animation/retarget.hpp`),
    its face rig the meta maps (`animation.face`, `face_rig.hpp`, the loose import's as well)
    and compressed within an error bound (`animation_compression.hpp`, in the manner of ACL: each channel fitted to the fewest keys a linear blend reproduces
    and quantised to 16 bits per component of its range, or kept as floats when its range is too wide, held so that no joint, and no point 3 cm from one, moves more than `max_error`,
    0.1 mm by default, from where the source puts it, measured in the model's space at every source key and halfway between;
    the meta's `animation.compression` sets the bound or, `false`, keeps the curves; read back into curves by `read_cooked_model`),
  - each audio asset whose meta's `format` is `vorbis` or `opus` encoded to it (`audio_encode.hpp`, with the engine's audio only, on libvorbis and libopus: a WAV or Ogg source decoded to float samples,
    resampled to 48 kHz for Opus through a windowed sinc (around the seam, for a clip whose meta sets `loop`),
    and written as Ogg Vorbis at the meta's `quality` or Ogg Opus at its `bitrate`, byte for byte the same for the same input),
    as `cooked/<guid>.ogg` or `.opus`, which the engine's mixer reads, and streams when long, for the source's path
    (an ambisonic clip, `"ambisonic": true` in its meta, four channels, is `source` or `vorbis`, Opus encoding taking two channels at most),
  - with the engine's audio, a viseme track for each dialogue line's audio in each locale whose string tables hold its text, `<audio path without its extension>.visemes.json` (`viseme_track.hpp`), unless the content has one there,
  - the rest copied,
  - the engine's built-in assets the game uses — named by path or GUID in its content, implied by a script that makes a label (the default font),
    or asked for by name (`cook_options::engine_assets`, `alpha_cook --engine-asset`) — cooked with it, the copied ones under `engine/<path>`,
  - the content of each plugin the project names (`plugin_content`, `cook_options::plugin_roots`) cooked whole, keeping the GUIDs of its meta files, the copied files under `<plugin>/<path>`,
  - a game's own `engine/<path>` or `<plugin>/<path>` overriding the engine's or the plugin's asset,
  - an asset manifest the database reads in place of the meta files (`asset_record::cooked` names the file that stands in for a source),
    optionally packed into one archive (`cook_options::archive`, `alpha_cook --archive`: `<output>/content.apak`, which the project file names as its content root and whose manifest the database reads inside it);
- the glTF 2.0 importer (`gltf_importer.hpp`, via the vendored `cgltf`), whose `import_gltf` produces a `gltf_document` —
  - `mesh_data` per primitive keyed by the file's canonical identity,
  - material descriptions (factors plus texture references, and the `KHR_materials_*` extensions it reads — clearcoat, sheen, anisotropy, specular, ior, transmission, volume, diffuse transmission
    — all of which the renderer draws),
  - textures (each with its sampler's wrap modes and filters, `texture_sampler.hpp`) and image references with their decoded pixels,
  - the node hierarchy with each node's default morph-target weights,
  - skins,
  - animation channels (translation, rotation, scale and morph-target weights),
  - each primitive's morph targets in `mesh_data::morph_targets` (`morph_targets.hpp`: which geometry can be morphed, the reach of its targets, and the CPU blend the GPU's morph pass is held to),
  - each mesh's line primitives as strands (`gltf_strands`, `strands.hpp`).

With the engine's physics it also builds navigation meshes (`navmesh_build.hpp`, namespace `assets::navmesh`, on Recast and Detour): the tiles of a mesh,
each built on its own from triangles in the engine's coordinates into the Detour tile data the runtime's navigation holds (`plan_tiles`, `tiles_touching`, `build_tile`; `to_recast` / `from_recast` turn the engine's +Z up into Recast's +Y up;
`tile_signatures`, a hash per tile of the triangles, links and area volumes it reads; an `area_volume` marks the walkable ground inside it as an area of its own, Recast's `rcMarkConvexPolyArea`, and each area's polygons and links carry the flags `input_geometry::area_flags` gives it) and reads and writes a baked mesh (`navmesh_data.hpp`: every tile's Detour data with its signature, the settings and the tiling, and the scene it was baked from, in a `.navmesh` file, an asset the cook checks and ships as it is, as `cooked/<guid>.anav`),
and builds the navigation volumes flying agents fly through (`nav_volume.hpp`: a sparse voxel octree of the free space inside a box around triangles, A* over its free leaves pulled straight by line of sight, `find_path`, and its signature and file, a `.navvolume` asset the cook checks and ships as it is, as `cooked/<guid>.anvv`).
A terrain's CPU data is `terrain.hpp`: its heightmap,
a square grid of 16-bit samples read from a 16-bit PNG (`.heightmap.png`) or raw little-endian R16 (`.r16`) and written back in either (`encode_heightmap`, `png_encode.hpp`'s `encode_png_gray16`),
the heightfield it makes placed at a size and a height scale (heights, normals, texture coordinates), the reserved splat value of a hole (a splat map texel whose four weights are 0, `is_terrain_hole`) and the mesh of one tile of it,
a grid of quads with skirts (`build_terrain_tile`);
a heightmap and a splat map (`.splatmap.png`) are assets of their own importers, `heightmap` and `splatmap`, which no texture claims and the cook checks and ships as they are.
A terrain of a streamed world is cut into a tile per cell of its grid (`terrain_tiles.hpp`: `plan_terrain_tiles`, `cut_terrain_tile`), each a terrain of its own whose heightmap shares its edge samples with its neighbours' and carries theirs one step beyond as its apron (`heightmap::apron`, written as a ring around it, `pad_heightmap` and `unpad_heightmap`), so the normals along a shared edge match, with its splat map's texels, the edges it shares and its place in the whole terrain's texture space;
`world_partition.hpp`'s `cut_streamed_objects` does so for the partition, an editor's save and the cook alike, each tile an object of the terrain, its heightfield collider, the scatters over it (on its root, or each on a node of its own under it, evaluated over the whole terrain at the cut and given to the tiles as baked placements, so they draw the whole terrain's copies once) and its `world_object` alone, boxed by its square and its heights, the rest of the object kept whole,
and splits a streamed foliage layer's plants (its `.foliage` file's, or its rules' scattered over the whole terrain on its node or over its area) among the cells, each cell's in a `.foliage` file of its own beside the cells (`streamed/`), every plant in one cell's file once (a layer of its own that is turned or scaled, has no plants or cannot be read streams whole);
the HLOD build reads a tile's apron, shared edges and place in the whole terrain as the runtime does.
Procedural placement is `scatter.hpp`: a rule (`scatter_rule`: a grid spacing with jitter, a density scaled by the terrain's splat layers and a mask, height and slope limits, a scale range, random yaw,
alignment to the normal, a sink and a seed) scatters copies over a terrain, each grid cell's choices hashed from the seed and the cell alone,
so the cells a terrain edit reaches are placed again on their own (`scatter_cells_over`, `scatter_cells_of_samples`, `scatter_cells`),
and baked placements are written and read as a `.scatter` file (`encode_scatter_placements`, `decode_scatter_placements`);
a rule's mask (`.mask.png`) and baked placements are assets of their own importers, `scatter_mask` and `scatter`, which the cook checks and ships as they are;
the component that draws them is `runtime/components/scatter_component.hpp`.
`terrain_edit.hpp` edits them: brushes that raise, lower, smooth or flatten the heightmap and paint a layer or cut a hole in the splat map around a point,
returning the samples and texels they changed (`apply_terrain_brush`), and the heights a heightfield collider is built from,
with the splat map's holes cut out (`terrain_collision_heights`, `is_terrain_sample_hole`).
A foliage layer's CPU data is `foliage.hpp`: its plants (a position, a yaw, a scale and a type each),
scattered over a ground by rules of density, height, slope and splat layer, each candidate drawn from a hash of its grid cell so a part of an area gets the plants the whole does
(`scatter_foliage`, over a terrain's `terrain_foliage_surface` or any other `foliage_surface`), erased within a brush (`erase_foliage`) and kept in a `.foliage` file (`encode_foliage`, `decode_foliage`).
It also reads and writes square RGBA16F textures with their mip chains as KTX2 files (`half_float_texture.hpp`),
the form of a reflection probe's baked capture (`reflection_capture.hpp`: the levels of a probe's prefiltered octahedral capture,
a `.probe.ktx2` asset its own `reflection_capture` importer claims apart from textures,
which the cook checks and ships as it is, as `cooked/<guid>.probe.ktx2`) and of a baked lightmap (`lightmap.hpp`: the diffuse light reaching a set of meshes' surfaces, laid out by their lightmap UVs,
a `.lightmap.ktx2` asset of the `lightmap` importer, cooked the same way, as `cooked/<guid>.lightmap.ktx2`),
of a baked irradiance volume (`irradiance_volume.hpp`: a grid of probes through a box, each with the light arriving from every direction and the mean and mean squared distance to the surfaces around it,
in octahedral tiles with borders, the grid in the KTX2 file's key/value data, a `.irradiance.ktx2` asset of the `irradiance_volume` importer, cooked the same way;
`sample_irradiance_volume`, the CPU twin of the shader's sampling, weights a point's eight nearest probes by nearness, facing and a Chebyshev visibility test, so light does not leak through walls),
and the CPU stages of a lightmap bake: a bounding volume hierarchy over triangles (`bvh.hpp`: built at the binned surface area heuristic's best splits, with `intersect_bvh`, the CPU twin of the GPU tracer's walk) and the layout,
rasterization and finishing of the lightmaps (`lightmap_bake.hpp`: each mesh a square of a lightmap sized by its surface area, the surface point at the centre of each texel it covers, and the traced light denoised, grown into the padding and given its levels).
Nothing here touches the device, so the asset cache runs its decodes and imports on the job pool.
