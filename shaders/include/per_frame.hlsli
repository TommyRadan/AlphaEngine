// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The view-globals block the scene pass uploads once per frame into set 0,
// binding BINDING_PER_FRAME: everything a scene shader knows about the
// view it renders, in one buffer. This is the one declaration of that
// block; every scene shader includes it rather than restating the layout.
// The lights and the shadow data stay in their own blocks of the same set
// (lights.hlsli, shadows.hlsli).
//
// A constant buffer, 1296 bytes, mirroring rendering_engine::view_globals
// (rendering_engine/passes/view_globals.hpp) byte-for-byte:
//     0   float4x4 viewMatrix
//    64   float4x4 projectionMatrix            carries the temporal-AA jitter
//   128   float4x4 viewProjectionMatrix        projectionMatrix * viewMatrix
//   192   float4x4 inverseViewMatrix
//   256   float4x4 inverseProjectionMatrix
//   320   float4x4 inverseViewProjectionMatrix
//   384   float4x4 prevViewProjectionMatrix    previous frame's, unjittered
//   448   float4 cameraPosition                xyz world position, w = 1
//   464   float4 viewport                      xy size in pixels, zw reciprocal
//   480   float4 time                          x seconds since start, y frame
//                                              delta in seconds (z, w unused)
//   496   float4 jitter                        xy the NDC jitter in
//                                              projectionMatrix, zw last frame's
//   512   float4 fogColor                      rgb colour, a = mode (0 none,
//                                              1 linear, 2 exp2)
//   528   float4 fogParams                     x near, y far, z density,
//                                              w height density
//   544   float4 heightFogParams               x falloff, y reference height,
//                                              z view distance the analytic
//                                              height fog starts at (the
//                                              volumetric fog's max distance
//                                              while it runs, else 0; w unused)
//   560   float4 reflectionTrace               the screen-space reflections'
//   576   float4 reflectionHistory             settings (ScreenSpaceReflectionParams,
//   592   float4 reflectionLens                include/screen_space_reflection_trace.hlsli),
//                                              0 while there is no history
//   608   float4 subsurface                    x 1 while the screen-space
//                                              subsurface diffusion runs
//                                              (include/subsurface.hlsli),
//                                              else 0
//   624   WindBlock wind                       the scene's wind
//                                              (include/wind.hlsli), all
//                                              zero without one
//  1200   float4 aerialPerspective             x where the near slices of the
//                                              aerial perspective volume end
//                                              and y where the far ones do, in
//                                              kilometres, z 1 for an
//                                              orthographic view, else 0; all
//                                              0 while the view has no volume
//                                              (include/aerial_perspective.hlsli)
//  1216   AerialPerspectiveEstimate aerialEstimate   what the reduced lit path
//                                              estimates the same air with
#ifndef AE_PER_FRAME_HLSLI
#define AE_PER_FRAME_HLSLI

#include "include/bindings.hlsli"
#include "include/wind.hlsli"

// rendering_engine::aerial_perspective_estimate (lighting/atmosphere.hpp).
struct AerialPerspectiveEstimate
{
    float4 rayleigh;           // xyz scattering at the ground per km, w one over the scale height
    float4 mie;                // scattering and extinction per km, one over the scale height, anisotropy
    float4 sun;                // xyz toward the sun, w the camera's height above the ground in km
    float4 sunLight;           // rgb the sun's light at the camera, w the planet's radius in km
    float4 multipleScattering; // rgb the light scattered more than once there, per unit of scattering
};

struct ViewGlobals
{
    float4x4 viewMatrix;
    float4x4 projectionMatrix;
    float4x4 viewProjectionMatrix;
    float4x4 inverseViewMatrix;
    float4x4 inverseProjectionMatrix;
    float4x4 inverseViewProjectionMatrix;
    float4x4 prevViewProjectionMatrix;
    float4 cameraPosition;
    float4 viewport;
    float4 time;
    float4 jitter;
    float4 fogColor;
    float4 fogParams;
    float4 heightFogParams;
    float4 reflectionTrace;
    float4 reflectionHistory;
    float4 reflectionLens;
    float4 subsurface;
    WindBlock wind;
    float4 aerialPerspective;
    AerialPerspectiveEstimate aerialEstimate;
};

[[vk::binding(BINDING_PER_FRAME, 0)]] ConstantBuffer<ViewGlobals> u_frame;

#endif // AE_PER_FRAME_HLSLI
