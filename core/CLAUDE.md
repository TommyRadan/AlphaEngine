# Core

`alpha_core` provides the engine's low-level types and services.
Keep it independent of other engine modules and SDL.
When core needs an OS or device service, define the contract here and let the runtime supply its implementation.
See [audio output](audio/audio.hpp) and [clipboard access](clipboard.hpp) for examples.

## Choosing the right primitive

- **Math.** Keep GLM behind [the math wrappers](math).
  For large worlds, subtract a nearby origin in double precision before narrowing to floats with `relative_to`.
- **Time.** [The clock](time.hpp) exposes scaled game time, unscaled elapsed time and the fixed-step accumulator.
  Choose explicitly how a new operation behaves during pause, single stepping and suspension.
- **Events.** [The event bus](event_engine.hpp) dispatches on the main thread.
  `emit` runs listeners immediately and can re-enter the caller.
  `enqueue` defers delivery until `flush`.
  Retain the subscription for as long as the listener is valid.
- **Work.** Use the [job pool](job_pool.hpp) for CPU work and [asynchronous I/O](vfs/async_io.hpp) for file requests.
  In a build without threads, jobs run inline and the engine services pending I/O between frames.
  Avoid waiting for work that needs the next frame to make progress.
- **Audio.** Keep the main-thread API separate from the device's mix callback.
  Pass changes through the command queue and keep referenced data alive until the mixer has consumed the change.

## State across binaries

A game module and the engine may compile the same headers into different binaries.
Put process-wide state in one engine `.cpp` file behind an exported, out-of-line accessor.
A template may cache the resulting ID, but must never allocate IDs from a private copy of the registry.
Use [`core::type_key`](type_key.hpp) for cross-binary identity.
Addresses can differ across binaries.

Keep the shared C runtime consistent across targets (`/MD` or `/MDd` on MSVC).
An allocation may change owners across a module boundary.
Callbacks, virtual functions and destructors still need their defining library loaded.

## Verification

Start with [core tests](../tests/core).
For changes to type identity or global state, include the [module state tests](../tests/runtime/module_state_tests.cpp) and a shared-engine consumer run.
