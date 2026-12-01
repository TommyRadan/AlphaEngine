// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// UI quads in drawable pixels: (0, 0) is the top-left corner, +x right,
// +y down. Nothing size-dependent is baked into a vertex (see ui_vertex in
// rendering_engine/materials/ui_material.hpp): the pivot and the corner
// offset are each an anchor, a fraction of the drawable, plus a pixel
// offset, resolved here against the size the ui pass publishes, so
// anchored and stretched elements follow a resize without a re-upload.
//
// The fragment stage composites straight onto the LDR swapchain: the
// texture modulated by the vertex colour. An image is tinted and the
// material's white texel reduces a flat quad to the colour itself. uv
// (0, 0) is the image's first row, which the y-down projection puts at the
// top.
//
// Built with UI_DISTANCE_FIELD, the texture is a glyph cache page of signed
// distance fields instead (one channel: 0.5 on a glyph's outline, rising
// inside it): the fragment takes the vertex colour, with the coverage of
// the outline as alpha, an edge as wide as one screen pixel wherever the
// glyph is scaled to.

#include "include/bindings.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float2 pivotAnchor : PIVOT_ANCHOR;
    [[vk::location(1)]] float2 pivotOffset : PIVOT_OFFSET;
    [[vk::location(2)]] float2 cornerAnchor : CORNER_ANCHOR;
    [[vk::location(3)]] float2 cornerOffset : CORNER_OFFSET;
    [[vk::location(4)]] float2 rotation : ROTATION; // (cos, sin); positive turns clockwise on screen
    [[vk::location(5)]] float2 uv : TEXCOORD0;
    [[vk::location(6)]] float4 color : COLOR0;
};

struct vertex_output
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 texCoord : TEXCOORD0;
    [[vk::location(1)]] float4 tint : COLOR0;
};

// The ui pass's per-frame block: the pixel-space orthographic projection
// and the drawable size it was built for (xy; zw its reciprocal).
struct UiFrame
{
    float4x4 projection;
    float4 viewport;
};

[[vk::binding(0, 0)]] ConstantBuffer<UiFrame> u_frame;

// Group 0 is the ui pass's UiFrame block at binding 0; the per-draw group
// carries only the texture, at a binding of its own.
[[vk::binding(1, 1)]] Texture2D tex;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 1)]] SamplerState tex_sampler;

vertex_output vs_main(vertex_input input)
{
    // The pivot snaps to a whole pixel so text laid out on integer offsets
    // from it stays texel-aligned wherever its anchor lands.
    float2 pivot = floor(input.pivotAnchor * u_frame.viewport.xy + input.pivotOffset + 0.5);
    float2 corner = input.cornerAnchor * u_frame.viewport.xy + input.cornerOffset;
    float2 turned = float2(input.rotation.x * corner.x - input.rotation.y * corner.y,
                           input.rotation.y * corner.x + input.rotation.x * corner.y);

    vertex_output output;
    output.texCoord = input.uv;
    output.tint = input.color;
    output.position = mul(u_frame.projection, float4(pivot + turned, 0.0, 1.0));
    return output;
}

float4 ps_main(vertex_output input) : SV_Target0
{
#ifdef UI_DISTANCE_FIELD
    float field = tex.Sample(tex_sampler, input.texCoord).r;
    // How much the field changes across one screen pixel, so the smoothed
    // edge stays a pixel wide at any scale.
    float width = max(fwidth(field), 1e-4) * 0.5;
    float coverage = smoothstep(0.5 - width, 0.5 + width, field);
    return float4(input.tint.rgb, input.tint.a * coverage);
#else
    return tex.Sample(tex_sampler, input.texCoord) * input.tint;
#endif
}
