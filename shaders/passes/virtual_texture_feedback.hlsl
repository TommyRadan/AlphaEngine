// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The virtual texture feedback pass
// (rendering_engine/passes/virtual_texture_feedback_pass.hpp): each draw
// whose material samples a virtual texture, drawn into a small RGBA8
// target, writes at every pixel the page its texture coordinate needs, the
// level its footprint asks for at the view's resolution
// (rendering_engine::encode_virtual_feedback). The draw's model matrix
// comes from its record in the draw-data buffer (group 1), the view's
// view-projection from group 0, and the virtual texture from the push
// constants.

#include "include/bindings.hlsli"
#include "include/virtual_texture.hlsli"

struct feedback_view
{
    float4x4 view_projection;
    // xy: the sub-pixel offset of this frame's feedback, in NDC units.
    float4 jitter;
};

struct feedback_push
{
    uint draw_index;
    // The virtual texture's id in the feedback.
    uint texture;
    // The levels of detail between the feedback's resolution and the
    // view's (log2 of the divisor), less the bias the material samples with.
    float lod_offset;
    uint padding;
    // The texture's layout and pages vectors (include/virtual_texture.hlsli).
    float4 layout;
    float4 pages;
};

struct feedback_draw
{
    float4x4 modelMatrix;
    float4x4 normalMatrix;
    float4x4 previousModelMatrix;
    uint4 joints;
    float4 lightmapScaleOffset;
    uint4 lightmap;
};

[[vk::push_constant]] ConstantBuffer<feedback_push> u_feedback;
[[vk::binding(0, 0)]] ConstantBuffer<feedback_view> u_view;
[[vk::binding(BINDING_DRAWS, 1)]] StructuredBuffer<feedback_draw> u_draws;

struct vertex_output
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

vertex_output vs_main([[vk::location(0)]] float3 position : POSITION,
                      [[vk::location(1)]] float2 uv : TEXCOORD0,
                      uint instance : SV_InstanceID)
{
    feedback_draw draw = u_draws[u_feedback.draw_index + instance];
    vertex_output output;
    output.position = mul(mul(u_view.view_projection, draw.modelMatrix), float4(position, 1.0));
    output.position.xy += u_view.jitter.xy * output.position.w;
    output.uv = uv;
    return output;
}

float4 ps_main(vertex_output input) : SV_Target0
{
    float4 layout = u_feedback.layout;
    float4 pages = u_feedback.pages;
    float levels = max(layout.w, 1.0);
    float lod = virtual_texture_lod(ddx(input.uv), ddy(input.uv), layout, pages) - u_feedback.lod_offset;
    uint level = (uint)clamp(floor(lod), 0.0, levels - 1.0);
    uint2 page = virtual_texture_page(saturate(input.uv) * layout.xy, level, layout);
    uint r = page.x & 0xFFu;
    uint g = page.y & 0xFFu;
    uint b = ((page.x >> 8) & 0xFu) | (((page.y >> 8) & 0xFu) << 4);
    uint a = (level & 0xFu) | (((u_feedback.texture + 1u) & 0xFu) << 4);
    return float4(r, g, b, a) / 255.0;
}
