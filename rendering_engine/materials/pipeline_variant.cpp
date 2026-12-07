// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/pipeline_variant.hpp>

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

    uint64_t pipeline_variant_key::pack() const
    {
        // Bit layout: [0, 48) keywords, [48, 51) blending, [51, 53) cull,
        // [53] front face, [54, 56) polygon, [56] depth test, [57] depth
        // write, [58, 61) depth compare, [61] depth only, [62] mesh. Every field fits
        // its width with room to spare.
        static_assert(static_cast<uint64_t>(gpu::compare_function::always) < 8, "depth compare packs into 3 bits");
        constexpr uint32_t keyword_bits = first_template_keyword_bit + max_template_keywords;
        static_assert(keyword_bits == 48, "the engine's and a template's keywords fill the low 48 bits");
        uint64_t packed = keywords;
        packed |= static_cast<uint64_t>(blending) << 48;
        packed |= static_cast<uint64_t>(cull) << 51;
        packed |= static_cast<uint64_t>(front) << 53;
        packed |= static_cast<uint64_t>(polygon) << 54;
        packed |= static_cast<uint64_t>(depth_test ? 1u : 0u) << 56;
        packed |= static_cast<uint64_t>(depth_write ? 1u : 0u) << 57;
        packed |= static_cast<uint64_t>(depth_compare) << 58;
        packed |= static_cast<uint64_t>(depth_only ? 1u : 0u) << 61;
        packed |= static_cast<uint64_t>(mesh ? 1u : 0u) << 62;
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
        key.blending = params.transparent ? params.blending : blend_mode::none;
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

    gpu::rasterizer_state to_rasterizer_state(const pipeline_variant_key& key)
    {
        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = key.cull;
        rasterizer.front = key.front;
        rasterizer.polygon = key.polygon;
        return rasterizer;
    }
} // namespace rendering_engine
