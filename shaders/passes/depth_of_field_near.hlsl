// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/depth_of_field.hlsli"
#include "include/fullscreen.hlsli"
#include "include/texture_size.hlsli"

// Depth of field, near field (depth_of_field_pass): a texel gathers the
// foreground blurred over it through the bokeh kernel, scaled by the widest
// near-field blur that reaches its tile (the dilated tiles), so the
// foreground spills past its silhouette over whatever lies behind it. A tap
// in front of the focus counts where its own blur reaches the texel, by the
// share of its colour that lands on one texel: the taps stand for the
// kernel's area, a tap of a narrower blur for proportionally more of its
// own. The result is the foreground's colour premultiplied by its coverage
// of the texel; a texel that is itself in the near field is covered at
// least as far as its own blur is wide, its own colour filling the rest.

[[vk::binding(0, 0)]] Texture2D setup;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState setup_sampler;
[[vk::binding(1, 0)]] Texture2D tiles;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState tiles_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int2 pixel = (int2)input.position.xy;
    int2 size = texture_size(setup, 0);
    int2 tileSize = texture_size(tiles, 0);
    float reach = tiles.Load(int3(min(pixel / DOF_TILE_SIZE, tileSize - 1), 0)).r;
    if (reach < 0.5)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    uint count = dof_tap_count();
    for (uint i = 0; i < count; ++i)
    {
        float4 tap = u_dof.taps[i];
        float4 value = setup.Load(int3(dof_tap_texel(pixel, tap.xy * reach, size), 0));
        float radius = max(-value.a, 0.0);
        float covers = saturate(radius - tap.z * reach + 1.0) * saturate(2.0 * radius - 1.0);
        float share = (reach * reach) / max(radius * radius, 1.0);
        sum += float4(value.rgb, 1.0) * (covers * share);
    }
    float3 color = sum.rgb / (float)count;
    float alpha = sum.a / (float)count;
    if (alpha > 1.0)
    {
        color /= alpha;
        alpha = 1.0;
    }

    float4 centre = setup.Load(int3(pixel, 0));
    float own = saturate(-2.0 * centre.a - 1.0);
    if (alpha < own)
    {
        color += centre.rgb * (own - alpha);
        alpha = own;
    }
    return float4(color, alpha);
}
