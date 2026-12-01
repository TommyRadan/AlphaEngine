// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The coordinate convention of every render target
// (rendering_engine/gpu/coordinate_convention.hpp): NDC is y-up, depth
// is [0, 1], and a texture coordinate (0, 0) is the top-left corner of
// the picture, so NDC and texture coordinates differ only by the
// direction of y.
#ifndef AE_COORDINATES_HLSLI
#define AE_COORDINATES_HLSLI

// NDC xy in [-1, 1] -> the texture coordinate of the same point of the
// picture (gpu::ndc_to_texture).
float2 ndc_to_uv(float2 ndc)
{
    return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

// A texture coordinate -> NDC xy (gpu::texture_to_ndc).
float2 uv_to_ndc(float2 uv)
{
    return float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
}

#endif // AE_COORDINATES_HLSLI
