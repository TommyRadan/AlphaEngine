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
//
// A quad with a gradient (its gradient's x, the mode, above 0) samples its
// texture as the gradient's ramp, at each fragment's place along the
// gradient, found from its offset from the shape's centre as
// gradient_coordinate in rendering_engine/ui/gradient.hpp finds it: the
// ramp times the vertex colour is its fill (modes 1 and 2, linear and
// radial), or the ramp times the border colour its border over a flat fill
// of the vertex colour (modes 3 and 4).
//
// A box shadow's quad (mode 5, outer, or 6, inset) carries the standard
// deviation of its blur and its offset in the rest of its gradient, its
// spread as its border width and the box as its shape: the shadow is the
// box moved by the offset and grown by the spread (an inset one's hole
// shrunk by it), blurred analytically by rounded_box_shadow, the twin of
// the one in rendering_engine/ui/shadow.hpp, and cut away under the box
// (outer) or kept inside it (inset); its colour is the vertex colour.
//
// A draw cut to a mask (the UiFrame block's mask, set by the ui pass per
// draw) keeps each pixel by the mask's rounded rect and its image's alpha.
//
// A glyph quad of a text shadow or outline (mode 7, distance field) carries
// how much of the field's range a texel spans, how far its outline moves
// out and its blur, the last two in pixels, turned into the field's range
// through the texels a screen pixel covers.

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
    [[vk::location(13)]] float4 gradient : GRADIENT; // (mode, direction or centre, circle)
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
    [[vk::location(6)]] nointerpolation float4 gradient : TEXCOORD4;
};

// The ui pass's per-frame block: the pixel-space orthographic projection
// and the drawable size it was built for (xy; zw its reciprocal), and the
// mask the draw is cut to: its rect's corners in pixels, and its corner
// radius, whether there is a mask and whether it takes its image's alpha;
// maskParams.w is 1 where the target encodes sRGB as it stores (a world
// panel's render texture), which the colour is then written to linear.
struct UiFrame
{
    float4x4 projection;
    float4 viewport;
    float4 maskRect;
    float4 maskParams;
};

[[vk::binding(0, 0)]] ConstantBuffer<UiFrame> u_frame;
// The mask's image, stretched over its rect; a white texel for none.
[[vk::binding(2, 0)]] Texture2D mask_tex;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState mask_sampler;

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
    output.gradient = input.gradient;
    output.position = mul(u_frame.projection, float4(pivot + turned, 0.0, 1.0));
    return output;
}

// The texels of a gradient's ramp (gradient_ramp_width in rendering_engine/ui/gradient.hpp).
static const float ramp_width = 256.0;

// Where a fragment local pixels from the centre of a box half pixels to
// each side falls along the quad's gradient: 0 at its start, 1 at its end.
float gradient_coordinate(float4 gradient, float2 local, float2 half_size)
{
    float mode = gradient.x;
    if (mode < 1.5 || (mode > 2.5 && mode < 3.5))
    {
        // Linear: along its direction, over the length the box measures across it.
        float2 direction = gradient.yz;
        float span = abs(2.0 * half_size.x * direction.x) + abs(2.0 * half_size.y * direction.y);
        return dot(local, direction) / max(span, 1e-4) + 0.5;
    }
    // Radial: from its centre to the box's corner farthest from it, a circle or an ellipse through it.
    float2 center = (gradient.yz - 0.5) * 2.0 * half_size;
    float2 offset = local - center;
    float2 far_corner = half_size + abs(center);
    if (gradient.w > 0.5)
    {
        return length(offset) / max(length(far_corner), 1e-4);
    }
    return length(offset / max(far_corner * 1.41421356, 1e-4));
}

// The shader's error function: Abramowitz and Stegun's 7.1.27.
float2 erf_approx(float2 x)
{
    float2 s = sign(x);
    float2 a = abs(x);
    float2 t = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a;
    t *= t;
    return s - s / (t * t);
}

float gaussian(float x, float sigma)
{
    return exp(-(x * x) / (2.0 * sigma * sigma)) / (2.50662827 * sigma);
}

// The coverage of a rounded rect half_size to each side of the origin with
// corners of radius, blurred by a Gaussian of deviation sigma, at point:
// integrated exactly across each row the box has there, sampled at eight
// rows along it (shadow_samples in rendering_engine/ui/shadow.hpp).
float rounded_box_shadow(float2 p, float2 half_size, float radius, float sigma)
{
    radius = min(radius, min(half_size.x, half_size.y));
    float low = p.y - half_size.y;
    float high = p.y + half_size.y;
    float start = clamp(-3.0 * sigma, low, high);
    float end = clamp(3.0 * sigma, low, high);
    float step = (end - start) / 8.0;
    float y = start + step * 0.5;
    float value = 0.0;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float row = p.y - y;
        float delta = min(half_size.y - radius - abs(row), 0.0);
        float curved = half_size.x - radius + sqrt(max(0.0, radius * radius - delta * delta));
        float2 integral = 0.5 + 0.5 * erf_approx((p.x + float2(-curved, curved)) * (0.70710678 / sigma));
        value += (integral.y - integral.x) * gaussian(y, sigma) * step;
        y += step;
    }
    return value;
}

// How much of the pixel at pixel the draw's mask keeps: its rounded rect's
// coverage, smoothed over a pixel, times its image's alpha there (the CPU
// twin is rounded_mask_coverage in rendering_engine/ui/mask.hpp); 1 with
// no mask.
float mask_coverage(float2 pixel)
{
    if (u_frame.maskParams.y < 0.5)
    {
        return 1.0;
    }
    float2 low = u_frame.maskRect.xy;
    float2 high = u_frame.maskRect.zw;
    float2 half_size = abs(high - low) * 0.5;
    float radius = clamp(u_frame.maskParams.x, 0.0, min(half_size.x, half_size.y));
    float2 q = abs(pixel - (low + high) * 0.5) - half_size + radius;
    float distance = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
    float coverage = saturate(0.5 - distance);
    if (u_frame.maskParams.z > 0.5)
    {
        float2 uv = (pixel - low) / max(high - low, 1e-4);
        coverage *= mask_tex.SampleLevel(mask_sampler, uv, 0.0).a;
    }
    return coverage;
}

float4 ps_shade(vertex_output input);

float4 ps_main(vertex_output input) : SV_Target0
{
    float4 color = ps_shade(input);
    color.a *= mask_coverage(input.position.xy);
    if (u_frame.maskParams.w > 0.5)
    {
        // The colours are sRGB-encoded; a target that encodes as it stores takes them linear.
        float3 encoded = saturate(color.rgb);
        color.rgb = select(encoded <= 0.04045, encoded / 12.92, pow((encoded + 0.055) / 1.055, 2.4));
    }
    return color;
}

float4 ps_shade(vertex_output input)
{
#ifdef UI_DISTANCE_FIELD
    float4 texel = tex.Sample(tex_sampler, input.texCoord);
    float field = texel.r;
    // How much the field changes across one screen pixel, so the smoothed
    // edge stays a pixel wide at any scale; a bold glyph's outline is moved
    // out by its weight (the shape's border width, 0 for regular text).
    float width = max(fwidth(field), 1e-4) * 0.5;
    float outline = 0.5 - input.shape.y;
    // A shadow's or outline's glyph: its outline moved out and softened by
    // pixels of the screen, through the field's range one of them spans.
    float2 texels;
    tex.GetDimensions(texels.x, texels.y);
    float2 across = ddx(input.texCoord * texels);
    float2 down = ddy(input.texCoord * texels);
    float field_per_pixel = input.gradient.y * sqrt(0.5 * (dot(across, across) + dot(down, down)));
    if (input.gradient.x > 6.5)
    {
        outline = max(outline - input.gradient.z * field_per_pixel, 0.02);
        width = max(width, 0.5 * input.gradient.w * field_per_pixel);
    }
    float coverage = smoothstep(outline - width, outline + width, field);
    // A quad whose border colour has alpha is an icon among the text: its
    // texture is an image, drawn as it is under the tint.
    return input.borderColor.a > 0.0 ? texel * input.tint : float4(input.tint.rgb, input.tint.a * coverage);
#else
    float4 color = tex.Sample(tex_sampler, input.texCoord) * input.tint;
    float4 borderColor = input.borderColor;
    if (input.gradient.x > 0.5 && input.gradient.x < 4.5)
    {
        // The ramp at the fragment's place along the gradient, its texels' centres from the first to the last.
        float t = saturate(gradient_coordinate(input.gradient, input.shapeLocal, input.shapeHalf));
        float u = (t * (ramp_width - 1.0) + 0.5) / ramp_width;
        float4 ramp = tex.SampleLevel(tex_sampler, float2(u, 0.5), 0.0);
        if (input.gradient.x < 2.5)
        {
            color = ramp * input.tint;
        }
        else
        {
            color = input.tint;
            borderColor = ramp * input.borderColor;
        }
    }

    // The signed distance from the rounded rect's outline, negative inside;
    // computed for every fragment so its derivative is taken in uniform
    // control flow.
    float radius = min(input.shape.x, min(input.shapeHalf.x, input.shapeHalf.y));
    float2 q = abs(input.shapeLocal) - input.shapeHalf + radius;
    float distance = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
    float width = max(fwidth(distance), 1e-4);
    float coverage = saturate(0.5 - distance / width);
    float border = input.shape.y > 0.0 ? saturate(0.5 + (distance + input.shape.y) / width) : 0.0;

    if (input.gradient.x > 4.5)
    {
        // A box shadow: the box (its shape) moved and grown, blurred, then cut by the box itself.
        bool inset = input.gradient.x > 5.5;
        float grow = inset ? -input.shape.y : input.shape.y;
        float2 shadow_half = max(input.shapeHalf + grow, 0.0);
        float shadow_radius = input.shape.x > 0.0 ? max(input.shape.x + grow, 0.0) : 0.0;
        float shadow = rounded_box_shadow(input.shapeLocal - input.gradient.zw, shadow_half, shadow_radius,
                                          max(input.gradient.y, 0.5));
        float alpha = inset ? (1.0 - shadow) * coverage : shadow * (1.0 - coverage);
        return float4(input.tint.rgb, input.tint.a * alpha);
    }

    float4 shaped = lerp(color, borderColor, border);
    shaped.a *= coverage;
    return input.shape.x > 0.0 || input.shape.y > 0.0 ? shaped : color;
#endif
}
