// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/pipeline_variant.hpp>

#include <cassert>

#include <rendering_engine/materials/material_parameters.hpp>

namespace rendering_engine
{
    gpu::shader_defines keyword_defines(uint64_t mask, const gpu::shader_defines& base)
    {
        gpu::shader_defines defines = base;
        for (const material_keyword keyword : all_material_keywords)
        {
            if ((mask & keyword_bit(keyword)) != 0)
            {
                defines.emplace_back(keyword_define(keyword), "");
            }
        }
        return defines;
    }

    gpu::shader_defines translucent_shadow_defines(translucent_shadow_mode mode, const gpu::shader_defines& base)
    {
        gpu::shader_defines defines = base;
        switch (mode)
        {
        case translucent_shadow_mode::opaque:
            break;
        case translucent_shadow_mode::dithered:
            defines.emplace_back("AE_SHADOW_DITHER", "");
            break;
        case translucent_shadow_mode::colored:
            defines.emplace_back("AE_SHADOW_COLOR", "");
            break;
        }
        return defines;
    }

    uint64_t pipeline_variant_key::pack() const
    {
        // Bit layout: [0, 49) keywords, [49, 52) blending, [52, 54) cull,
        // [54] front face, [55, 57) polygon (3, which no polygon mode takes,
        // for a key that draws edges), [57] depth test, [58] depth
        // write, [59, 62) depth compare, [62] depth only, [63] mesh. Every
        // field fits its width. A depth-only key blends nothing (its
        // blending is always none, @ref depth_prepass_variant), so its
        // blending bits hold the surface flag instead; a capture key blends
        // nothing either (@ref surface_capture_variant), and its blending
        // bits hold 7, which no blend mode takes.
        static_assert(static_cast<uint64_t>(gpu::compare_function::always) < 8, "depth compare packs into 3 bits");
        constexpr uint32_t keyword_bits = first_template_keyword_bit + max_template_keywords;
        static_assert(keyword_bits == 49, "the engine's and a template's keywords fill the low 49 bits");
        uint64_t packed = keywords;
        static_assert(static_cast<uint64_t>(blend_mode::multiply) < 7, "blend modes leave 7 to the capture flag");
        const uint64_t blend_bits = depth_only ? static_cast<uint64_t>(surface ? 1u : 0u)
                                    : capture  ? 7u
                                               : static_cast<uint64_t>(blending);
        packed |= blend_bits << 49;
        packed |= static_cast<uint64_t>(cull) << 52;
        packed |= static_cast<uint64_t>(front) << 54;
        static_assert(static_cast<uint64_t>(gpu::polygon_mode::point) < 3, "polygon modes leave 3 to the edges flag");
        packed |= (edges ? 3u : static_cast<uint64_t>(polygon)) << 55;
        packed |= static_cast<uint64_t>(depth_test ? 1u : 0u) << 57;
        packed |= static_cast<uint64_t>(depth_write ? 1u : 0u) << 58;
        packed |= static_cast<uint64_t>(depth_compare) << 59;
        packed |= static_cast<uint64_t>(depth_only ? 1u : 0u) << 62;
        packed |= static_cast<uint64_t>(mesh ? 1u : 0u) << 63;
        return packed;
    }

    pipeline_variant_key
    make_pipeline_variant_key(const material_params& params, uint64_t keywords, gpu::front_face front)
    {
        pipeline_variant_key key{};
        key.keywords = keywords;
        if (params.wireframe)
        {
            key.keywords |= keyword_bit(material_keyword::wireframe);
        }
        else
        {
            key.keywords &= ~keyword_bit(material_keyword::wireframe);
        }
        // Like WIREFRAME, the fog keyword follows the param, never the
        // caller's mask, so a fogged surface always compiles the fog blend
        // and a fog-less one never does.
        if (params.fog)
        {
            key.keywords &= ~keyword_bit(material_keyword::no_fog);
        }
        else
        {
            key.keywords |= keyword_bit(material_keyword::no_fog);
        }
        // An order-independent surface draws into the targets the
        // order-independent transparency pass composites, through their own
        // blend states, so its key carries the keyword in place of a
        // blending preset.
        const bool order_independent = params.transparent && params.order_independent;
        if (order_independent)
        {
            key.keywords |= keyword_bit(material_keyword::order_independent);
        }
        else
        {
            key.keywords &= ~keyword_bit(material_keyword::order_independent);
        }
        key.blending = params.transparent && !order_independent ? params.blending : blend_mode::none;
        key.cull = params.double_sided ? gpu::cull_mode::none : gpu::cull_mode::back;
        key.front = front;
        key.polygon = params.wireframe ? gpu::polygon_mode::line : gpu::polygon_mode::fill;
        key.depth_test = params.depth_test;
        // Transparent surfaces never write depth, whatever the param says:
        // forcing it here — rather than trusting a caller to also flip
        // @c depth_write whenever it flips @c transparent — means the
        // transparent queue's back-to-front draws always blend against
        // what is already in the depth buffer instead of occluding one
        // another as they draw, even for a material a caller only set
        // @c transparent on.
        key.depth_write = params.transparent ? false : params.depth_write;
        return key;
    }

    pipeline_variant_key edges_variant(const pipeline_variant_key& key)
    {
        // The packed word holds edges in place of the polygon mode, so only
        // a line key may draw edges.
        assert(key.polygon == gpu::polygon_mode::line && "edges_variant: only a wireframe key draws edges");
        pipeline_variant_key edges = key;
        edges.edges = true;
        return edges;
    }

    pipeline_variant_key depth_prepass_variant(const pipeline_variant_key& key)
    {
        // The keywords stay: they pick the vertex module, and the pre-pass
        // must run exactly the one the scene pass will, or the two could
        // round a vertex differently. So do the rasterizer fields, which
        // decide which fragments a triangle covers at all. Blending has no
        // attachment to act on, so it is normalised away rather than
        // splitting otherwise identical depth-only variants.
        pipeline_variant_key prepass = key;
        prepass.blending = blend_mode::none;
        prepass.depth_test = true;
        prepass.depth_write = true;
        prepass.depth_compare = gpu::compare_function::less;
        prepass.depth_only = true;
        return prepass;
    }

    pipeline_variant_key surface_prepass_variant(const pipeline_variant_key& key)
    {
        pipeline_variant_key prepass = depth_prepass_variant(key);
        prepass.surface = true;
        return prepass;
    }

    pipeline_variant_key surface_capture_variant(const pipeline_variant_key& key)
    {
        pipeline_variant_key capture = key;
        capture.blending = blend_mode::none;
        capture.cull = gpu::cull_mode::none;
        capture.depth_test = true;
        capture.depth_write = true;
        capture.depth_compare = gpu::compare_function::less;
        capture.depth_only = false;
        capture.surface = false;
        capture.mesh = false;
        capture.capture = true;
        return capture;
    }

    gpu::attachment_formats surface_capture_attachments()
    {
        gpu::attachment_formats formats{};
        formats.color[0] = gpu::texture_format::rgba8_unorm;
        formats.color[1] = gpu::texture_format::rgba16_float;
        formats.color[2] = gpu::texture_format::rgba16_float;
        formats.color_count = 3;
        formats.has_depth = true;
        formats.depth = gpu::texture_format::depth24;
        return formats;
    }

    pipeline_variant_key depth_prepassed_variant(const pipeline_variant_key& key)
    {
        pipeline_variant_key prepassed = key;
        prepassed.depth_write = false;
        prepassed.depth_compare = depth_prepassed_compare;
        return prepassed;
    }

    gpu::depth_state to_depth_state(const pipeline_variant_key& key)
    {
        gpu::depth_state depth{};
        depth.test_enabled = key.depth_test;
        depth.write_enabled = key.depth_write;
        depth.compare = key.depth_compare;
        return depth;
    }

    gpu::blend_state to_blend_state(blend_mode mode)
    {
        gpu::blend_state blend{};
        blend.enabled = mode != blend_mode::none;
        if (!blend.enabled)
        {
            return blend;
        }

        blend.op = gpu::blend_op::add;
        switch (mode)
        {
        case blend_mode::additive:
            blend.src = gpu::blend_factor::src_alpha;
            blend.dst = gpu::blend_factor::one;
            break;
        case blend_mode::subtractive:
            // dst - src * alpha: darkens by the alpha-weighted source,
            // the mirror of additive.
            blend.op = gpu::blend_op::reverse_subtract;
            blend.src = gpu::blend_factor::src_alpha;
            blend.dst = gpu::blend_factor::one;
            break;
        case blend_mode::multiply:
            blend.src = gpu::blend_factor::zero;
            blend.dst = gpu::blend_factor::src_color;
            break;
        case blend_mode::normal:
        case blend_mode::none:
            blend.src = gpu::blend_factor::src_alpha;
            blend.dst = gpu::blend_factor::one_minus_src_alpha;
            break;
        }
        return blend;
    }

    bool draws_order_independent(const pipeline_variant_key& key)
    {
        return !key.depth_only && (key.keywords & keyword_bit(material_keyword::order_independent)) != 0;
    }

    gpu::blend_state order_independent_blend_state()
    {
        gpu::blend_state blend{};
        blend.enabled = true;
        blend.src = gpu::blend_factor::one;
        blend.dst = gpu::blend_factor::one;
        blend.op = gpu::blend_op::add;
        return blend;
    }

    gpu::attachment_formats order_independent_attachments(gpu::texture_format depth_format)
    {
        gpu::attachment_formats formats{};
        formats.color[0] = order_independent_accumulation_format;
        formats.color[1] = order_independent_optical_depth_format;
        formats.color_count = 2;
        formats.has_depth = true;
        formats.depth = depth_format;
        return formats;
    }

    gpu::rasterizer_state to_rasterizer_state(const pipeline_variant_key& key)
    {
        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = key.cull;
        rasterizer.front = key.front;
        rasterizer.polygon = key.polygon;
        return rasterizer;
    }
} // namespace rendering_engine
