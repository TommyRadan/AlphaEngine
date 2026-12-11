// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The instance masks of the ray-tracing scene
// (rendering_engine/lighting/ray_tracing_scene.hpp), as a ray query's
// InstanceInclusionMask takes them. A shadow-casting instance carries both
// bits and one that casts no shadow, which the scene places only for the
// path tracer, the second alone: every effect but the path tracer traces
// RAY_TRACING_CASTERS and so sees the shadow casters alone, as it always
// has, while the path tracer traces RAY_TRACING_EVERY and sees every mesh
// its software hierarchy holds.
#ifndef AE_RAY_TRACING_MASKS_HLSLI
#define AE_RAY_TRACING_MASKS_HLSLI

// rendering_engine::ray_tracing_casters_mask
#define RAY_TRACING_CASTERS 0x01u
// rendering_engine::ray_tracing_every_mask
#define RAY_TRACING_EVERY 0x02u

#endif // AE_RAY_TRACING_MASKS_HLSLI
