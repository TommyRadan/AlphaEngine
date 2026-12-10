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
// glyph is scaled to. There a quad's border width is the weight a bold
// glyph's outline moves out by, and a border colour with alpha marks an
// icon among the text, whose texture is drawn as an image.
//
// A colour quad may be cut to a rounded rect with a border (a panel's
// border-radius and border-width): the vertex carries the shape's corners,
// placed from the pivot as its own corner is, its radius and border width
// and the border's colour. The fragment measures its signed distance from
// the shape's outline, keeps the coverage inside it, smoothed over one
// screen pixel, and blends the border colour over the band within the
// border width of it. With a radius and a border of 0 the quad draws as
// it is.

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
    [[vk::location(7)]] float2 shapeMinAnchor : SHAPE_MIN_ANCHOR;
    [[vk::location(8)]] float2 shapeMinOffset : SHAPE_MIN_OFFSET;
    [[vk::location(9)]] float2 shapeMaxAnchor : SHAPE_MAX_ANCHOR;
    [[vk::location(10)]] float2 shapeMaxOffset : SHAPE_MAX_OFFSET;
    [[vk::location(11)]] float2 shape : SHAPE; // (corner radius, border width) in pixels
    [[vk::location(12)]] float4 borderColor : COLOR1;
};

struct vertex_output
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 texCoord : TEXCOORD0;
    [[vk::location(1)]] float4 tint : COLOR0;
    // The fragment's offset from the shape's centre, in pixels before rotation.
    [[vk::location(2)]] float2 shapeLocal : TEXCOORD1;
    [[vk::location(3)]] nointerpolation float2 shapeHalf : TEXCOORD2;
    [[vk::location(4)]] nointerpolation float2 shape : TEXCOORD3;
    [[vk::location(5)]] nointerpolation float4 borderColor : COLOR1;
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

    float2 shapeMin = input.shapeMinAnchor * u_frame.viewport.xy + input.shapeMinOffset;
    float2 shapeMax = input.shapeMaxAnchor * u_frame.viewport.xy + input.shapeMaxOffset;

    vertex_output output;
    output.texCoord = input.uv;
    output.tint = input.color;
    output.shapeLocal = corner - (shapeMin + shapeMax) * 0.5;
    output.shapeHalf = abs(shapeMax - shapeMin) * 0.5;
    output.shape = input.shape;
    output.borderColor = input.borderColor;
    output.position = mul(u_frame.projection, float4(pivot + turned, 0.0, 1.0));
    return output;
}

float4 ps_main(vertex_output input) : SV_Target0
{
#ifdef UI_DISTANCE_FIELD
    float4 texel = tex.Sample(tex_sampler, input.texCoord);
    float field = texel.r;
    // How much the field changes across one screen pixel, so the smoothed
    // edge stays a pixel wide at any scale; a bold glyph's outline is moved
    // out by its weight (the shape's border width, 0 for regular text).
    float width = max(fwidth(field), 1e-4) * 0.5;
    float outline = 0.5 - input.shape.y;
    float coverage = smoothstep(outline - width, outline + width, field);
    // A quad whose border colour has alpha is an icon among the text: its
    // texture is an image, drawn as it is under the tint.
    return input.borderColor.a > 0.0 ? texel * input.tint : float4(input.tint.rgb, input.tint.a * coverage);
#else
    float4 color = tex.Sample(tex_sampler, input.texCoord) * input.tint;

    // The signed distance from the rounded rect's outline, negative inside;
    // computed for every fragment so its derivative is taken in uniform
    // control flow.
    float radius = min(input.shape.x, min(input.shapeHalf.x, input.shapeHalf.y));
    float2 q = abs(input.shapeLocal) - input.shapeHalf + radius;
    float distance = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
    float width = max(fwidth(distance), 1e-4);
    float coverage = saturate(0.5 - distance / width);
    float border = input.shape.y > 0.0 ? saturate(0.5 + (distance + input.shape.y) / width) : 0.0;

    float4 shaped = lerp(color, input.borderColor, border);
    shaped.a *= coverage;
    return input.shape.x > 0.0 || input.shape.y > 0.0 ? shaped : color;
#endif
}
