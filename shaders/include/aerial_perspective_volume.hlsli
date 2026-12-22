// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The aerial perspective volume of a view (rendering_engine::aerial_perspective_pass):
// what the air between the camera and a point does to the point's light, over
// the view's frustum. The GPU twin of the slices and the lookup of
// rendering_engine/lighting/atmosphere.hpp.
//
// The volume holds 64 by 64 columns, one along each of as many directions
// even over the view, the first and the last at its edges. A column's texels
// are its slices twice over: first the light scattered in up to each slice's
// distance, then the transmittance up to it. The slices lie at distances
// growing with the square of the slice up to range.x kilometres, then by a
// constant factor up to range.y, past the end of the atmosphere.
#ifndef AE_AERIAL_PERSPECTIVE_VOLUME_HLSLI
#define AE_AERIAL_PERSPECTIVE_VOLUME_HLSLI

// aerial_perspective_size and the slice counts beside it, in atmosphere.hpp.
static const uint AERIAL_PERSPECTIVE_SIZE = 64;
static const uint AERIAL_PERSPECTIVE_NEAR_SLICES = 32;
static const uint AERIAL_PERSPECTIVE_FAR_SLICES = 16;
static const uint AERIAL_PERSPECTIVE_SLICES = AERIAL_PERSPECTIVE_NEAR_SLICES + AERIAL_PERSPECTIVE_FAR_SLICES;
static const uint AERIAL_PERSPECTIVE_SLICE_STEPS = 2;

// What the air along a ray does to the light from its far end: the camera
// sees radiance * transmittance + inScattering.
struct aerial_perspective_sample
{
    float3 inScattering;
    float3 transmittance;
};

// The distance of a slice from the camera, in kilometres.
float aerial_perspective_slice_distance(uint slice, float2 range)
{
    const uint lastNear = AERIAL_PERSPECTIVE_NEAR_SLICES - 1;
    if (slice <= lastNear)
    {
        float x = (float)slice / (float)lastNear;
        return range.x * x * x;
    }
    float x = (float)(slice - lastNear) / (float)AERIAL_PERSPECTIVE_FAR_SLICES;
    return range.x * pow(range.y / range.x, x);
}

// Where a distance in kilometres falls among the slices: the slice before it
// plus the share of the way to the next, linear in the distance between.
float aerial_perspective_slice_coordinate(float kilometres, float2 range)
{
    const float lastNear = (float)(AERIAL_PERSPECTIVE_NEAR_SLICES - 1);
    float x = kilometres <= range.x ? sqrt(max(kilometres, 0.0) / range.x) * lastNear
                                    : lastNear + log(kilometres / range.x) / log(range.y / range.x) *
                                                     (float)AERIAL_PERSPECTIVE_FAR_SLICES;
    uint slice = (uint)clamp(x, 0.0, (float)(AERIAL_PERSPECTIVE_SLICES - 2));
    float before = aerial_perspective_slice_distance(slice, range);
    float after = aerial_perspective_slice_distance(slice + 1, range);
    return (float)slice + saturate((kilometres - before) / (after - before));
}

// The air between the camera and the point that many kilometres away through
// the point ndc of the view.
aerial_perspective_sample sample_aerial_perspective(Texture3D volume,
                                                    SamplerState volumeSampler,
                                                    float2 ndc,
                                                    float kilometres,
                                                    float2 range)
{
    const float size = (float)AERIAL_PERSPECTIVE_SIZE;
    const float slices = (float)AERIAL_PERSPECTIVE_SLICES;
    float2 uv = (saturate(ndc * 0.5 + 0.5) * (size - 1.0) + 0.5) / size;
    float w = (aerial_perspective_slice_coordinate(kilometres, range) + 0.5) / (2.0 * slices);
    aerial_perspective_sample air;
    air.inScattering = volume.SampleLevel(volumeSampler, float3(uv, w), 0.0).rgb;
    air.transmittance = volume.SampleLevel(volumeSampler, float3(uv, w + 0.5), 0.0).rgb;
    return air;
}

#endif // AE_AERIAL_PERSPECTIVE_VOLUME_HLSLI
