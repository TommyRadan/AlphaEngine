// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Sampling a virtual texture (rendering_engine/resources/virtual_texture.hpp)
// through its page table: the software path every backend runs.
//
// A virtual texture is three things a material binds:
// - its page table, an RGBA8 texture with a level per level of the virtual
//   texture, one texel per page: the atlas slot's column (R) and row (G) of
//   the page or of its nearest resident ancestor, the level that slot holds
//   (B), and 1 in A once any page above it is resident
//   (rendering_engine::virtual_page_table_entry);
// - the physical page atlas the slots are in, each page with a border of
//   its neighbours' texels, sampled bilinearly;
// - two float4s: layout (the image's share of the virtual extent across and
//   down, the pages across level 0, the level count) and pages (the page
//   size and border in texels, one over the atlas's texels across, and 1
//   when the texels are sRGB-encoded, which the atlas stores as they are).
//
// The level is the one the screen-space footprint of the texture
// coordinate asks for, plus a bias, blended with the next coarser one by
// the fraction between them, as trilinear filtering does. A level whose
// page is not resident reads its nearest resident ancestor, so a sample
// always has data, only coarser.
#ifndef AE_VIRTUAL_TEXTURE_HLSLI
#define AE_VIRTUAL_TEXTURE_HLSLI

// The level of detail a texture coordinate's derivatives ask for, in levels
// of the virtual texture's level 0. uv is in the image's [0, 1] square.
float virtual_texture_lod(float2 uv_dx, float2 uv_dy, float4 layout, float4 pages)
{
    float texels = layout.z * pages.x;
    float2 dx = uv_dx * layout.xy * texels;
    float2 dy = uv_dy * layout.xy * texels;
    float footprint = max(dot(dx, dx), dot(dy, dy));
    return 0.5 * log2(max(footprint, 1e-12));
}

// The page of level `level` (clamped to the texture's) that covers uv, in
// the extent's [0, 1] square.
uint2 virtual_texture_page(float2 extent_uv, uint level, float4 layout)
{
    uint across = max((uint)layout.z >> level, 1u);
    return min((uint2)(extent_uv * across), (uint2)(across - 1u));
}

// One level's bilinear sample: the page table names the resident slot and
// its level, and the texel is found inside that slot's page.
float4 virtual_texture_sample_level(Texture2D page_table,
                                    Texture2D atlas,
                                    SamplerState atlas_sampler,
                                    float2 extent_uv,
                                    uint level,
                                    float2 extent_dx,
                                    float2 extent_dy,
                                    float4 layout,
                                    float4 pages)
{
    uint2 page = virtual_texture_page(extent_uv, level, layout);
    float4 entry = page_table.Load(int3(page, level)) * 255.0 + 0.5;
    if (entry.a < 128.0)
    {
        return float4(0.5, 0.5, 0.5, 1.0);
    }
    uint resident = (uint)entry.b;
    float across = (float)max((uint)layout.z >> resident, 1u);
    float2 page_uv = extent_uv * across;
    float2 in_page = clamp(page_uv - floor(min(page_uv, across - 1e-3)), 0.0, 1.0);
    float stride = pages.x + 2.0 * pages.y;
    float2 texel = floor(entry.rg) * stride + pages.y + in_page * pages.x;
    float scale = across * pages.x * pages.z;
    return atlas.SampleGrad(atlas_sampler, texel * pages.z, extent_dx * scale, extent_dy * scale);
}

// The sRGB transfer decoded, per channel.
float3 virtual_texture_srgb_to_linear(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

// The virtual texture's colour at uv (the image's [0, 1] square, clamped),
// linear: an sRGB-encoded texture is decoded after the filtering.
float4 sample_virtual_texture(Texture2D page_table,
                              Texture2D atlas,
                              SamplerState atlas_sampler,
                              float2 uv,
                              float4 layout,
                              float4 pages,
                              float lod_bias)
{
    float2 extent_uv = saturate(uv) * layout.xy;
    float2 dx = ddx(uv) * layout.xy;
    float2 dy = ddy(uv) * layout.xy;
    float levels = max(layout.w, 1.0);
    float lod = clamp(virtual_texture_lod(ddx(uv), ddy(uv), layout, pages) + lod_bias, 0.0, levels - 1.0);
    uint fine = (uint)floor(lod);
    uint coarse = min(fine + 1u, (uint)levels - 1u);
    float4 colour = virtual_texture_sample_level(page_table, atlas, atlas_sampler, extent_uv, fine, dx, dy, layout, pages);
    if (coarse != fine)
    {
        float4 next =
            virtual_texture_sample_level(page_table, atlas, atlas_sampler, extent_uv, coarse, dx, dy, layout, pages);
        colour = lerp(colour, next, frac(lod));
    }
    if (pages.w > 0.5)
    {
        colour.rgb = virtual_texture_srgb_to_linear(colour.rgb);
    }
    return colour;
}

#endif // AE_VIRTUAL_TEXTURE_HLSLI
