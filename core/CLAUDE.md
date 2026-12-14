# `core`

This file holds the detail of the `core` module; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

The foundation module, in plain C++ with no SDL; nothing here depends on `platform`, `assets`, `runtime`, `rendering_engine` or `external` (see Dependency rules in the root `CLAUDE.md`).

It holds:

- math (`core::math` — `vec2`/`vec3`/`vec4`, `mat3`/`mat4`, `quat`, the double-precision `dvec3` and `dmat4` world positions are held in (each widening from and narrowing to its float counterpart implicitly, with `relative_to` narrowing a position or a matrix as an offset from a nearby origin), and snake_case free functions `dot`, `cross`, `normalize`, `length`, `lerp`, `look_at`, `perspective`, `ortho`, `translate`, `rotate`,
  `scale`, `inverse`, `transpose` — thin GLM wrappers with identical memory layout, so a shader constant upload uses `value.data()`, defined inline in their headers,
  which reach GLM through `core/math/detail/glm.hpp`, the one header that includes it and that only the `core/math` headers include — plus the angle constants every module shares, `pi`,
  `two_pi` and `half_pi` (`core/math/constants.hpp`), and `float_to_half` / `half_to_float` (`core/math/half.hpp`), the binary16 conversion a CPU-side upload to a 16-bit float texture goes through);
- logging (`core/log.hpp`, see Conventions in the root `CLAUDE.md`; it writes to stderr and to whatever `core::logging::sink`s are added through `add_sink`, line by line, or, while `set_buffered` is on
  — the engine's frame loop — in batches: at once for a warning or worse, at every `flush` (the end of each frame), at exit and from the crash handler,
  which writes stderr with the OS's own `write`; a message's per-category level is looked up without a lock);
- the generic settings machinery (`core::settings_registry`, resolved once by `core::load_settings` from compiled defaults, then `<pref path>/settings.json`, then `ALPHAENGINE_*` environment variables,
  then the command line, each layer overriding the last, keeping a record of the layer that gave each field its value and of what each layer gave it,
  `core::settings_sources` in `core/settings_sources.hpp`, which the application hands a tool) that every module's own settings section registers against —
  - `core::input_settings`;
  - `platform::window_settings`;
  - `rendering_engine`'s graphics, camera, shadow and post-process settings;
  - the content-root, diagnostics and time settings `runtime::engine_settings` bundles;
- `core::time` (on `std::chrono::steady_clock`; every duration in seconds as a `double` — the frame's delta scaled by the game time scale, the unscaled real delta,
  both from a real delta clamped to `max_delta_time` (the `time.max_delta` setting) so a stall reaches the frame as one bounded step, the fixed step and the total time — plus the time scale itself,
  0 meaning paused, a single step of a paused clock (`step`: the next tick advances the game by exactly one fixed step, then the clock is paused again), and the fixed-step accumulator,
  with the game time the steps drained add up to, `fixed_time`, which stands still while paused and falls behind real time when a long frame drops steps;
  a fixed frame time, `set_fixed_frame_time` from the `time.frame_time` setting, replaces the wall clock for reproducible runs and is not clamped;
  `set_suspended` stops the game's time while the game is suspended, whatever its scale, which comes back on resuming);
- the slot-allocated `core::pool<T>` container;
- the clipboard's text (`core/clipboard.hpp`: `clipboard_text`, `set_clipboard_text`), through a backend the platform installs, the process's own text without one;
- `core::event_bus`, a process-wide synchronous typed publish/subscribe hub (`subscribe<E>`, `emit<E>`, `enqueue<E>`, `flush`; reentrant, main-thread-only;
  each event type has its own channel of listeners and its own typed queue, so neither emitting nor enqueuing type-erases or allocates per event, and a listener id names a slot-map entry,
  so unsubscribing is constant-time, its tombstone compacted after the dispatch);
- `core::job_pool`, the engine's one worker pool (`hardware_concurrency() - 1` workers, within `alpha::config::thread_limit` less the I/O thread's in the threaded web build, none without threads, shared by every parallel workload, Jolt's jobs included) and a thread-safe subsystem;
- the CPU profiler (`core/profiler.hpp`: `PROFILE_SCOPE("name")` times the enclosing scope as a zone on the calling thread, `PROFILE_FRAME()` marks a frame,
  `PROFILE_THREAD(name)` names the thread's timeline, `PROFILE_COUNTER(name, value)` records a sample of a counter, kept in a ring of its own per counter and exported as a counter track;
  each thread records into a ring of its own, which `core::profiler::snapshot` copies and `write_chrome_trace` exports as Chrome trace JSON for `chrome://tracing` or Perfetto;
  the macros compile to nothing without `ALPHAENGINE_PROFILING`, which the `ALPHAENGINE_PROFILER` CMake option defines, in the tools configurations (Debug and Development) by default;
  a zone's name is stored, not copied, so it is a string literal or a `core::string_id`'s interned text);
- `core::spsc_queue`, a bounded lock-free queue between one producer and one consumer thread;
- CPU memory tracking (`core/memory_tracking.hpp`: a counter of live bytes, live allocations and peak bytes per subsystem tag — `audio`, `physics`, `scripting`, `io`, `other`
  — updated with relaxed atomics from any thread;
  nothing replaces the global allocator,
  so a subsystem reports what it holds: Jolt's allocation functions and the Lua state's allocator charge every block, `tracking_allocator<T, tag>` charges a standard container's storage,
  and a `tracked_block` kept beside a buffer charges its bytes for as long as it lives, as a decoded audio clip's does; AlphaEditor's Memory panel shows them);
- `core::input` (up to `input_settings::max_players` local players, each with its own action/axis state read from the keyboard, mouse or gamepad devices assigned to it
  — the keyboard and mouse start on player 0, where the single-player API with no player argument reads;
  keys are read by physical position and a key or button reports an edge only when its state changes, so an OS key repeat is no new press;
  a gamepad is assigned by platform joystick id, automatically on connect or explicitly through `assign_gamepad`,
  and its player is remembered by the device key `gamepad_connected` carries (GUID plus serial), since a reconnected pad gets a new id;
  `rebind_action`/`rebind_axis` replace one player's bindings for an already-registered name, `listen_for_next_input` drives that from the next input one of the player's own devices reports,
  and `load_user_bindings`/`save_user_bindings` read and write those per-player rebinds as JSON at a caller-given path;
  each player's last device, the keyboard and mouse or a gamepad of a family (`gamepad_connected::m_family`, from `SDL_GetGamepadType`), is kept (`last_device`),
  and an action's prompt is the icon name of its binding on that device, else the other (`prompt`, `prompt_icon`: `key_space`, `mouse_left`, `playstation_south`), `prompt_revision` advancing with a change of device or binding;
  a press another reader takes, the UI's, reaches no binding: `set_pointer_claim` and `set_key_claim` are asked on each mouse button and key press, and a press claimed, and its release, are left out;
  `touches` lists the fingers on the window during the last rendered frame (`touch_point`: id, position, motion, pressed, released), latched by `end_frame`, a finger the UI claims as it touches down left out,
  and the mouse the OS makes from the first finger drives gameplay's cursor and left button unless `set_touch_drives_mouse(false)`, the UI taking fingers as pointers of their own either way);
- `core::input_simulator` (`core/input_simulation.hpp`: keys, the mouse and virtual gamepads pressed by code, queued on the event bus as the events the platform layer emits, so the next flush delivers them to the input and the UI as a device's; Lua's `input.simulate`, which director scripts drive menus by);
- `core::audio` (a software mixer, voices, listeners and a clip cache, with no dependency on the renderer,
  playing and decoding through the `core::audio_output` / `core::audio_decoder` interfaces in `core/audio/audio_backend.hpp` that the engine fills with the platform's;
  the device pulls the mix on its own thread through the render function `audio_output::open` is handed, the voices belong to that thread,
  and the main thread's calls reach it through a lock-free command queue, so the public API is main-thread-only and never waits for the mix;
  WAV is decoded through the decoder hook, and Ogg Vorbis and Ogg Opus, mono or stereo, by core's own decoder (`core/audio/ogg_audio.hpp`, on libogg, libvorbis and libopus: `read_ogg_audio_info` reads the codec, rate, channels and length from a file's first and last pages,
  and `ogg_audio_decoder` decodes bytes fed in pieces of any size to stereo float at the stream's rate, trimmed to the last page's granule position),
  told apart by the file's bytes, a decoded Ogg clip keeping its own rate (`audio_clip::sample_rate`), which the mix resamples from;
  `set_path_resolver` maps the path a clip is asked for to the file read, which the engine points at the cook's output;
  a clip at least `set_stream_threshold` seconds long (10 by default) in a format a stream plays — mono or stereo 16-bit or float WAV, `core/audio/wav.hpp`, or Ogg Vorbis or Opus
  — is not decoded: `load_clip` returns a clip that says where its samples lie (`audio_clip::stream`), and each voice that plays it gets an `audio_stream` (`core/audio/audio_stream.hpp`),
  a two-second ring of stereo float frames that `audio::update` keeps filled by reads on the engine's I/O thread (`set_io`) — a WAV file's frames a chunk at a time by range reads,
  an Ogg file's bytes one read ahead of a decoder that decodes on the main thread straight into the ring, at most a chunk per update, going back to the file's first audio page at a loop with the headers it read
  — and the mix plays from at the file's rate, as silence where a read has not landed yet, so music and ambience cost the ring rather than the decoded clip;
  a spatial voice is turned down by its distance from the listener along its curve (`core::audio_attenuation`, `core/audio/audio_attenuation.hpp`: linear, the default, falling to silence at the maximum distance, inverse or exponential, which hold their gain past it, or up to eight custom points),
  which the mix evaluates per block, and muffled by its occlusion (`set_occlusion`: a gain and a one-pole low-pass, which the mix eases to over `k_occlusion_ease_seconds`, the cutoff evenly in octaves);
  a spatial voice is shaped beyond its distance curve by plain functions the mix and the main thread share (`core/audio/audio_spatial.hpp`): Doppler, its playback rate scaled by its and the active listener's speeds along the line between them (`set_motion`, `set_listener_velocity`; `doppler_ratio`, the `audio` settings' `speed_of_sound` and `doppler_scale`, `set_doppler`, a factor per voice, 0 (none) until set, held between half and twice the rate and eased across blocks, `doppler_rate` reading it),
  directivity, a cone around its facing with a gain and a low-pass beyond it (`audio_cone`, `cone_filtering`), spread, a radius within which it widens from a point to all around the listener, panned or through the head model (`spread_width`),
  and the air's absorption, a low-pass falling with distance on a distance curve (`audio_air_absorption`, `air_cutoff`), the cone's and the air's cutoffs taken with the occlusion's by the same filter (`audio_spatial_shape`, `set_shape`);
  a spatial voice is placed against the active listener's head as `audio.spatialization` says (`core::audio_spatialization`, `core/audio/audio_hrtf.hpp`, `set_spatialization`):
  `panning`, the default, pans it in stereo by how far to the listener's side it is,
  and `hrtf` renders a voice of a mono clip (`audio_clip::source_channels`) binaurally, for headphones, through a structural model of the head after Brown and Duda that needs no measured data
  — each ear's delay and head-shadow shelf and five pinna echoes, computed per block from the voice's direction in the listener's head frame (its right and up axes, `set_listener_transform`) and glided across the block, at a fixed cost per voice (`core::hrtf_renderer`) —
  a voice crossfading between the two over a block when the setting changes, and a stereo clip staying panned;
  the mix plays to the speakers `audio.speakers` names (`core::audio_speakers`, `core/audio/audio_speakers.hpp`, `set_speakers`: `stereo`, the default, `headphones`, which places a spatial voice through the head model whatever the spatialization, `quad`, `5.1` and `7.1`, in SDL's channel order) at their channel count, every bus, effect and ducking rule with it (a reverb gives each channel a tail of its own, decorrelated by its line lengths, and a convolution each its side's response, the LFE left dry);
  over more than two speakers a spatial voice is placed by vector-base amplitude panning (`vbap_gains`), its spread towards all of them at constant power, a non-spatial one on the front pair, and any voice sends its `lfe_send` to the LFE (`set_lfe_send`);
  the device opens with the layout's channels, or, when it plays fewer (`audio_output::device_channels`), with the most of 8, 6, 4 and 2 it does, the mix folded into them by the ITU-R BS.775 downmix (`downmix_matrix`, `output_channels`);
  a change of layout opens the device again and makes every effect anew, and the web build, where a browser offers two channels, falls back to stereo with a warning;
  a clip its import settings call ambisonic (`set_clip_settings_resolver`, the asset's meta's `"ambisonic": true`, which the engine reads) is a first-order AmbiX field, W, Y, Z and X (SN3D), kept in its four channels decoded whole or streamed (`audio_clip::channels`, `ogg_audio_decoder`'s output channels, Vorbis or Opus of mapping 1 or 2, `audio_stream`, `wav_streamable`),
  and the mix turns it with the listener's head and decodes it in phase to the speakers, to two cardioids on stereo, or to six virtual speakers through the head model on headphones, rather than placing it;
  every voice mixes into a bus (`audio_play_params::bus`) and every bus into its parent
  — master, with music, effects, voice and ui under it (`audio_buses`) and up to sixteen in all with those `add_bus` adds — the mix rendering blocks of 256 frames,
  each bus summing its voices and children,
  running its chain of up to four effects on the sum (`add_effect`: an EQ band, low- and high-pass filters, a compressor, a limiter, a delay, a reverb and a convolution reverb, `core::audio_effect` in `core/audio/audio_effects.hpp`,
  made and owned on the main thread and run by the mix, which takes a parameter change, `set_effect_params`, from the next block, so a script animates one frame by frame;
  a convolution plays a measured room, an impulse response (`load_impulse_response`: a WAV or Ogg clip decoded whole, never streamed, resampled to the mix's rate, trimmed and normalised, cut into partitions of the mix's block whose spectra it makes once, `core::audio_impulse_response` in `core/audio/audio_convolution.hpp`),
  after a pre-delay, at a wet and a dry gain, by uniformly partitioned overlap-save convolution through core's own real FFT (`core::real_fft`, `core/audio/audio_fft.hpp`),
  with no latency for any size of call (`core::audio_convolver`: a part of a block takes its first partition directly),
  and plays a second response beside the first from the same history of input spectra, so one is replaced, or the two cross-fade, without a tail cut short;
  the main thread keeps a replaced response alive until the mix has applied the change, as it does a stopped voice's clip),
  scaled by its volume (zero while muted) ramped across the block,
  then by the gain of the ducking rules on it (`add_duck`: a target bus turned down while a trigger bus's level in the block before is above a threshold, with an attack and a release),
  and `apply_snapshot` blends the buses a snapshot names to its volumes and mutes over a time on the main thread;
  `play` gives up to `k_max_logical_voices` (512) voices at once, each with a priority (`audio_play_params::priority`, 0 to 255),
  of which the most important, their priority times how loud they are at the active listener (gain, distance curve, occlusion and buses' volumes, weighed in `play` and `update`), hold the mix's slots,
  at most `max_voices` (`set_max_voices`, the `audio.max_voices` setting, 32 by default, up to the 64 slots of `k_max_voices`),
  and the rest are virtual: silent, their place moving on by time, pitch and the time scale on the main thread, real again from there fading in over a block, a voice losing its slot fading out over one in it,
  and a streamed one giving up its ring while virtual and starting a new one at its place (`audio_stream::start_at`: a WAV by a range read, an Ogg by bisecting the file on its pages' granule positions, `find_ogg_page`, and `ogg_audio_decoder::seek`);
  `audio_play_params::start_offset` starts a voice part way into its clip, and `playback_position` says how far one has played, where the mix's last block left it;
  a voice plays at the game's time scale (`set_time_scale`), holding its place in silence at 0, unless `audio_play_params::unscaled` plays it at real time whatever the scale (a tool's audition while the game is held, a pause menu's sounds), and while the mix is suspended (`set_suspended`, the game's window hidden or the application in the background) every voice holds its place in silence, an unscaled one too;
  a voice plays a procedural sound in place of a clip when its `audio_play_params::graph` is set (`core/audio/audio_graph_voice.hpp`: an `audio_graph_program`, the flat list of steps an audio graph asset compiles to, oscillators, noise, envelopes, biquad filters, delays, math and clip players, each writing a register of a block's frames, and an `audio_graph_instance` of it with its registers, state and delay histories made on the main thread, which the mix renders a block at a time with no allocation),
  through the same buses, distance curve, occlusion, spatial shape and head model as a clip's, Doppler rendering its block at the mix's rate over the ratio, until it is stopped or reaches its stop frame, its parameters and triggers reaching it through the command queue (`set_graph_parameter`, `fire_graph_trigger`, the parameters kept while it is virtual);
  the mix keeps a clock of the frames it has rendered (`mix_frame`), and a voice starts and ends on an exact frame of it (`audio_play_params::start_frame` and `stop_frame`, `set_stop_frame`),
  silent and holding its place before its start, a streamed one's ring filled ahead of it, so voices scheduled for one frame stay sample-aligned and music lands on a beat;
  named concurrency groups (`define_concurrency`, `audio_play_params::concurrency`) and a clip's limit (`audio_play_params::clip_limit`) hold how many voices play at once by a rule (`audio_limit_rule`:
  stop the oldest, quietest, farthest or lowest-priority voice, which fades out over a block, or refuse the new one);
  `voice_counts` and `is_virtual` tell which voices are real, and a `--stats-out` line carries the counts as its `audio` object;
  `core::audio_settings` (`core/audio/audio_settings.hpp`) is the `audio` settings section, each built-in bus's volume, the spatialization and the most voices mixed at once, which the engine applies as the mixer starts and writes back to the user's settings file,
  `core::write_settings_section`, the file `core::settings_load_result::settings_file` names);
- `core::sha256` (`core/sha256.hpp`: SHA-256, incremental, for keys machines share, the derived data cache's);
- `core::guid` (`core/guid.hpp`: 128 random bits, nil when zero, written as 32 hex digits — the identity the asset database gives every asset);
- `core::vfs` (the mount points the asset loaders and the script host read files through, whole files or byte ranges (`read_file_range`, `file_size`);
  a mount, made with or without a mount prefix (`engine:/fonts/a.ttf` reads `fonts/a.ttf` from a mount made under `engine`, unless an unprefixed mount above it holds `engine/fonts/a.ttf`, which overrides it; an unprefixed path never reaches a prefixed mount),
  is a loose directory (`directory_mount`, writable unless made read-only) or a packed archive (`core/vfs/archive.hpp`: the `.apak` format, `archive_writer`, which `alpha_cook --archive` writes through,
  and the read-only `archive_mount`,
  which reads its table once and then each entry or range with one read of its bytes through a `core::byte_source` (`core/vfs/byte_source.hpp`: a range of a blob read whole, from any thread at once
  — a local file opened per read, so any thread reads with no lock, bytes in memory, or the web build's fetch by range, `platform/web_content.hpp`;
  a source whose range is not at hand yet (`ready`) can fetch it ahead without blocking, `byte_source::fetch`, which `vfs::fetch` reaches through the mount);
  an archive may list removed paths, a content patch's, and a mount that removes a path hides a lower mount's file there from reads, lookups and listings, `vfs_mount::removes`);
  the VFS shares a mount with whoever else holds it, as the asset database holds the content root's to read its manifest through;
  `list_directory` lists the files every mount holds in a directory and `remove_file` deletes a file where a read finds it) and `core::async_io` (`core/vfs/async_io.hpp`: the engine's I/O thread, `engine::io`, a thread of its own rather than a job-pool worker since a read blocks on the disk: whole-file and range reads,
  and whole-file writes (`async_io::write`, the bytes the request owns, written where `vfs::write_file` writes), through a VFS, served by priority and then in the order they came,
  re-prioritised or cancelled until they start, each returning an `io_ticket` to wait on or poll and an optional completion run on the I/O thread;
  in a build without threads (`ALPHA_WITH_THREADS` 0, the single-threaded web build) it has no thread: the engine serves the queue at the start of each frame (`serve_pending`), and a ticket's wait serves it on the waiting thread;
  there a read whose bytes the mount has to fetch first (`vfs::fetch`) stays queued, behind the others, until they have arrived, and a wait on it fails, naming the path, rather than block the browser's main thread;
  the bytes of a finished read are charged to the `io` memory tag until taken, and a write's until it is written);
- `core::os` (the OS services core itself needs, on the C++ standard library alone: file I/O, UTF-8 paths, reading the environment, local time, directory-watch polling;
  plus a TCP listener and connection, `core/os/tcp_socket.hpp`, on POSIX sockets or Winsock, which the script debugger serves its client through on the loopback interface and the derived data cache's server on every interface).

## The network transport

`core::net` (`core/net/transport.hpp`, with the engine's networking, `ALPHAENGINE_WITH_NETWORKING`) is a `server` and its `client`s exchanging messages over UDP,
built on yojimbo (`cmake/networking.cmake`, linked privately: no yojimbo header reaches the engine's).
A server listens on the address its clients reach it by (it binds every interface on its port; port 0 asks the system for a free one, and the server starts again on it,
since a connect token names the port) for up to `transport_settings::max_clients`;
a client connects with a connect token it makes from the `key` both sides share (`random_key`, `key_to_hex`, `key_from_hex`), which the server checks against its key, its address and the protocol id,
and every packet after the handshake is encrypted with per-connection keys (ChaCha20-Poly1305).
A message is a byte payload on one of two channels: `delivery::reliable` (exactly once, in order, resent until acknowledged; a payload past `inline_capacity`, 1 KiB,
goes as a block fragmented across packets, up to `max_block_bytes`) and `delivery::unreliable` (at most `inline_capacity`, sent once);
packets past 1 KiB are fragmented and reassembled.
Neither side reads a clock: `update(time)` sends what was queued, receives, advances the connections to the time given (resends, timeouts,
the simulator's delayed packets) and queues the messages (`receive`) and, on the server, the clients connecting and leaving (`poll_event`);
a connection silent for `timeout_seconds` times out, and a client's `status` and `failure` say why it failed or ended.
A `message_filter` (`set_message_filter`, on either side) sees each message as `update` receives it and takes the ones it claims before they are queued,
which is how replication (`runtime/replication/`) reads its own beside the game's;
a client's `id` is the one it connected as.
`set_conditions` simulates latency, jitter, loss and duplicated packets on what that side sends, at any time, and `stats` gives a connection's round trip, jitter, loss, bandwidth (over the older half of its last 256 packets, so 0 for its first seconds) and packet counts.
yojimbo is initialised while any server,
client or key generation needs it;
its log, and netcode's and reliable's, reach the engine's under the `net` category.
The unit tests (`tests/core/net_transport_tests.cpp`) run a server and clients over the loopback interface with the time advanced by the test.

## Global state across binaries

The engine can be one shared library, with game code in an executable or a module library beside it, so the process may hold more than one binary compiled from the engine's headers.
Every piece of process-wide state has exactly one home,
in the engine binary (the shared library, or the executable that links the static engine): a namespace-scope or function-local static in a `.cpp` file behind an accessor the engine defines out of line and exports (`ALPHA_API`) —

- the event-type and component-type tables (`core/event_engine.cpp`, `runtime/component.cpp`),
- the interned strings (`core/string_id.cpp`),
- the log and its levels (`core/log.cpp`),
- the node pool and node-handle registry,
- the process VFS,
- the profiler's thread buffers (`core/profiler.cpp`),
- the reflection registry (`runtime::default_type_registry`),
- the shader library and cache.

Nothing process-wide lives in a header: an inline function or a template may cache what such an accessor returned (`component_type_id<C>()`, `detail::event_type_index<E>()`),
since every binary's copy of the cache holds the same value, but never hand state out of its own.
The settings, the job pool, the event bus and the other subsystems are no globals at all: the engine owns them and hands them out through `runtime::engine_services`.

A type's identity across binaries is its `core::type_key` (`core/type_key.hpp`), a hash of its name, never the address of a template's static or of its `std::type_info`,
which differ between binaries under hidden visibility (and which libc++'s `std::type_index` compares).
A registry that more than one binary reaches keys its types by it: the component type ids, the event bus's channels, the reflection registry's lookup by type and the render passes' resource slots.

**Memory across binaries.** Every binary links the same C and C++ runtime as a shared library
— on Windows the DLL C runtime (`/MD`, `/MDd` in Debug; `CMAKE_MSVC_RUNTIME_LIBRARY` in the root `CMakeLists.txt`, which fails the configure of a game that chose a static one, and `alpha_add_game()`), elsewhere the system's
— so there is one heap: memory one binary allocates another may free.
A module hands the engine what it allocates (a component the engine's scene destroys, a behaviour, a listener or a system the engine's subsystems keep),
and the engine hands a module what the engine allocated (a string, a vector), and whoever owns it last frees it.
What does not cross is code: an object whose destructor, virtual functions or `std::function` target are a module's code must be gone before that module's library unloads,
which is the module loader's to see to.
