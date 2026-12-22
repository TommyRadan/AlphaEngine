// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file pipeline_variant.hpp
 * @brief The pure, device-free half of the material system: the keyword
 *        bits a material can compile its shaders with, the key that names
 *        one pipeline variant of a @ref material_template, and the
 *        translation of the shared @ref material_params surface onto
 *        fixed-function GPU state.
 *
 * Everything here is plain data and constexpr-friendly: pure functions
 * over the key encoding, the keyword-to-define mapping and the
 * blend / depth / rasterizer mapping, with no device needed.
 */

#pragma once

#include <array>
#include <cstdint>

#include <core/export.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/view_depth.hpp>

namespace rendering_engine
{
    // Named blend equation presets. @c normal is straight alpha
    // compositing; the rest map onto the matching source/destination
    // factors (see @ref to_blend_state). @c none leaves blending
    // disabled regardless of @c transparent.
    enum class blend_mode : uint8_t
    {
        none,
        normal,
        additive,
        subtractive,
        multiply,
    };

    // How a transparent surface casts its shadow (see
    // @ref material_params::translucent_shadow). The shadow passes read it
    // from each caster's material; it is no part of the variant key.
    enum class translucent_shadow_mode : uint8_t
    {
        // As an opaque surface does: the whole of it blocks the light.
        opaque,
        // Through a dither of the shadow map's texels in proportion to
        // its opacity, which the receivers' filtering averages into a
        // shadow as dark as the surface is opaque.
        dithered,
        // As coloured glass does: it blocks no light, and filters what
        // passes through it by its colour, the more the more opaque it is.
        colored,
    };

    // The shared parameter surface every material instance carries.
    // These are data-only knobs; @ref make_pipeline_variant_key folds
    // them into the variant key and @ref to_depth_state /
    // @ref to_blend_state / @ref to_rasterizer_state translate the key
    // onto the fixed-function state baked into the pipeline. Every field
    // is mutable at runtime through the @ref material setters: a change
    // that alters the key rebinds the instance to another variant of its
    // template (looked up, or built once, in the template's cache).
    struct material_params
    {
        // Whether the surface participates in alpha blending. When
        // false the pipeline blend stage stays disabled (the object
        // is opaque) no matter what @c blending selects.
        bool transparent{false};

        // Surface opacity in [0, 1]. Not part of the variant key: it is
        // uploaded into the material's parameter block for shaders that
        // consume it (the standard material multiplies it into the
        // output alpha).
        float opacity{1.0f};

        // Disable back-face culling so both faces rasterize. Maps to
        // @c cull_mode::none; otherwise back faces are culled.
        bool double_sided{false};

        // Blend equation preset applied when @c transparent is set.
        blend_mode blending{blend_mode::normal};

        // Rasterize edges only. Maps to @c polygon_mode::line and
        // defines @c WIREFRAME for the shaders.
        bool wireframe{false};

        // Depth comparison against the existing buffer. When off the
        // surface always passes the depth test.
        bool depth_test{true};

        // Whether passing fragments write their depth back. Ignored when
        // @c transparent is set: @ref make_pipeline_variant_key forces the
        // pipeline's depth write off for the transparent queue regardless
        // of this value, so a caller that sets one without the other still
        // gets correct back-to-front blending.
        bool depth_write{true};

        // Whether the scene fog and the air of the atmosphere blend over the
        // surface. Off, the lit materials compile a variant with no fog code
        // at all (@c NO_FOG) — for skyboxes, in-world UI, emissive markers.
        // The unlit materials never apply either, so the flag has no effect
        // on them.
        bool fog{true};

        // Whether a transparent surface blends through weighted blended
        // order-independent transparency instead of the sorted transparent
        // queue: it accumulates into the order-independent transparency
        // pass's targets (passes/order_independent_transparency_pass.hpp),
        // which composite over the scene as @c normal blending would, so
        // intersecting and overlapping surfaces need no order and never pop.
        // Ignored while @c transparent is off, and on a template whose
        // shaders cannot write those targets
        // (@ref material_template::order_independent), whose surfaces stay
        // in the sorted queue. The @c blending preset does not apply to such
        // a surface.
        bool order_independent{false};

        // How the surface casts its shadow while @c transparent is set
        // (passes/translucent_shadow.hpp): as an opaque surface does (the
        // default), dithered in proportion to its opacity, or coloured,
        // filtering the light through it by its colour. The directional
        // light's cascades take a coloured caster into a transmittance map
        // beside their depth; the local lights' atlas and the virtual
        // shadow map cast it dithered. A template whose shadow casters
        // cannot read the surface's opacity casts it opaque. Ignored while
        // @c transparent is off; not part of the variant key.
        translucent_shadow_mode translucent_shadow{translucent_shadow_mode::opaque};
    };

    // Shader keywords: each bit becomes a @c #define injected ahead of
    // both stages when a variant is compiled (@ref keyword_defines), so
    // a material that has no normal map compiles a shader with no normal-
    // map sampling rather than branching on a uniform per fragment. The
    // bit positions are stable — they are part of the variant key and of
    // the SPIR-V cache digest through the define text. The engine's
    // keywords take bits 0 to 32 of a 64-bit keyword mask, a template's own
    // the 16 from bit 33 (@ref template_keyword_bit), and bits 49 to 63 are
    // free.
    enum class material_keyword : uint64_t
    {
        use_albedo_map = 1u << 0,
        use_normal_map = 1u << 1,
        use_metallic_map = 1u << 2,
        use_roughness_map = 1u << 3,
        use_emissive_map = 1u << 4,
        use_occlusion_map = 1u << 5,

        // One packed occlusion / roughness / metallic map (R / G / B,
        // the glTF convention) bound at the metalness slot. Replaces
        // the metallic and roughness maps above and supplies occlusion
        // from R unless @c use_occlusion_map is set as well.
        use_orm_map = 1u << 6,

        // The vertex stream carries a tangent (location 3) so the
        // normal map can build its TBN basis. Without it the pipeline
        // reads a tangent-less record and normal mapping is off.
        has_tangents = 1u << 7,

        // Wireframe rasterization (@c polygon_mode::line); shaders may
        // shade the edges unlit. Set from @ref material_params::wireframe.
        wireframe = 1u << 8,

        // Skeletal skinning: the vertex stream carries four joint indices
        // and weights (the skinned record) and the per-draw group a
        // joint-matrix palette the vertex stage blends by. A template
        // that supports it swaps its vertex and per-draw layouts for the
        // skinned ones (see @ref material_template_descriptor).
        skinned = 1u << 9,

        // The surface ignores the scene fog and the aerial perspective: the
        // lit fragment shaders skip both, so the variant carries no fog code.
        // Inverted (rather than USE_FOG) so the default, fogged variant
        // keeps a zero keyword mask and the SPIR-V it always had. Set
        // from @ref material_params::fog.
        no_fog = 1u << 10,

        // Alpha-tested (cut-out) surface: the fragment stage discards
        // where the surface alpha falls below the material's cutoff and
        // writes the rest fully opaque. A variant with it stays out of the
        // depth pre-pass (whose depth-only pipelines have no fragment
        // stage to discard in), and the shadow passes draw its casters
        // through their alpha-tested pipeline. Only the standard material
        // sets it.
        alpha_test = 1u << 11,

        // Instanced geometry: a second vertex stream, stepped once per
        // instance, carries each instance's model matrix and tint
        // (mesh_instance, as an instanced_mesh uploads it), which place
        // and tint the instance in place of the draw's model matrix. A
        // template that supports it appends its
        // @ref material_template_descriptor::instance_layout.
        instanced = 1u << 12,

        // The standard material's KHR_materials_specular maps: the
        // specular map's alpha scales the specular factor, the specular
        // colour map's RGB tints the specular colour. Both read through
        // the material's shared extension sampler (standard_material.hpp).
        use_specular_map = 1u << 13,
        use_specular_color_map = 1u << 14,

        // The standard material's clear coat (KHR_materials_clearcoat): a
        // second, dielectric specular layer over the surface, of the
        // material's clear coat factor and roughness. Set while the factor
        // is above 0.
        use_clearcoat = 1u << 15,

        // The clear coat's maps, sampled only in the clear coat's variant:
        // the clear coat map's R scales its factor, the clear coat
        // roughness map's G its roughness, and the clear coat normal map
        // (with @c has_tangents) gives the layer a normal of its own. They
        // read through the material's shared extension sampler.
        use_clearcoat_map = 1u << 16,
        use_clearcoat_roughness_map = 1u << 17,
        use_clearcoat_normal_map = 1u << 18,

        // The standard material's sheen (KHR_materials_sheen): a lobe for
        // cloth that scatters light back at grazing angles, of the
        // material's sheen colour and roughness, over the surface below
        // it. Set while the sheen colour is above black.
        use_sheen = 1u << 19,

        // The sheen's maps, sampled only in the sheen's variant: the sheen
        // colour map's RGB scales its colour, the sheen roughness map's A
        // its roughness. They read through the material's shared extension
        // sampler.
        use_sheen_color_map = 1u << 20,
        use_sheen_roughness_map = 1u << 21,

        // The standard material's anisotropy (KHR_materials_anisotropy): its
        // specular lobe stretched along a direction in the tangent plane, by
        // the material's anisotropy strength and rotation. Set while the
        // strength is above 0; drawn only with the tangent frame
        // (has_tangents), the lobe isotropic without it.
        use_anisotropy = 1u << 22,

        // The anisotropy's map, sampled only in the anisotropy's variant:
        // its RG, from [0, 1] to [-1, 1], turn the direction in the tangent
        // frame, its B scales the strength. It reads through the material's
        // shared extension sampler.
        use_anisotropy_map = 1u << 23,

        // The standard material's scattering profile: each light's diffuse
        // term pre-integrated over the surface's curvature, softening and
        // colouring the terminator and the shadows' edges. Set while the
        // profile's radius and colour are above 0.
        use_subsurface = 1u << 24,

        // The surface lets light through (KHR_materials_transmission): its
        // fragment stage reads the copy of the opaque scene colour
        // (passes/scene_color_copy.hpp) behind it, so the scene pass draws
        // the variant after its opaque queue, in the transmissive one
        // (@ref render_queue::transmissive), and keeps it out of the depth
        // pre-pass. Set while the standard material's transmission factor
        // is above 0.
        use_transmission = 1u << 25,

        // The transmission's map, sampled only in its variant: its R scales
        // the transmission factor. It reads through the material's shared
        // extension sampler.
        use_transmission_map = 1u << 26,

        // The standard material's volume (KHR_materials_volume), with
        // @c use_transmission: the transmitted light refracts through a
        // volume of the material's thickness and is attenuated by its
        // attenuation colour and distance. Set while the thickness is above
        // 0; without it the surface is a thin wall.
        use_volume = 1u << 27,

        // The volume's map, sampled only in its variant: its G scales the
        // thickness. It reads through the material's shared extension
        // sampler.
        use_thickness_map = 1u << 28,

        // The standard material's diffuse transmission
        // (KHR_materials_diffuse_transmission): diffuse light through a thin
        // surface lit from behind (leaves, paper), of the material's diffuse
        // transmission factor and colour. Set while the factor is above 0.
        use_diffuse_transmission = 1u << 29,

        // The diffuse transmission's maps, sampled only in its variant: the
        // diffuse transmission map's A scales its factor, the diffuse
        // transmission colour map's RGB its colour. They read through the
        // material's shared extension sampler.
        use_diffuse_transmission_map = 1u << 30,
        use_diffuse_transmission_color_map = 1u << 31,

        // The surface writes the order-independent transparency targets
        // (shaders/include/order_independent.hlsli): its colour, weighted by
        // its depth and opacity, to the accumulation target and its optical
        // depth to the optical depth target, in place of the scene colour.
        // Set from @ref material_params::order_independent on a transparent
        // surface of a template that supports it.
        order_independent = uint64_t{1} << 32,
    };

    constexpr uint64_t keyword_bit(material_keyword keyword)
    {
        return static_cast<uint64_t>(keyword);
    }

    constexpr uint32_t material_keyword_count = 33;

    // Every keyword, in bit order.
    constexpr std::array<material_keyword, material_keyword_count> all_material_keywords = {
        material_keyword::use_albedo_map,
        material_keyword::use_normal_map,
        material_keyword::use_metallic_map,
        material_keyword::use_roughness_map,
        material_keyword::use_emissive_map,
        material_keyword::use_occlusion_map,
        material_keyword::use_orm_map,
        material_keyword::has_tangents,
        material_keyword::wireframe,
        material_keyword::skinned,
        material_keyword::no_fog,
        material_keyword::alpha_test,
        material_keyword::instanced,
        material_keyword::use_specular_map,
        material_keyword::use_specular_color_map,
        material_keyword::use_clearcoat,
        material_keyword::use_clearcoat_map,
        material_keyword::use_clearcoat_roughness_map,
        material_keyword::use_clearcoat_normal_map,
        material_keyword::use_sheen,
        material_keyword::use_sheen_color_map,
        material_keyword::use_sheen_roughness_map,
        material_keyword::use_anisotropy,
        material_keyword::use_anisotropy_map,
        material_keyword::use_subsurface,
        material_keyword::use_transmission,
        material_keyword::use_transmission_map,
        material_keyword::use_volume,
        material_keyword::use_thickness_map,
        material_keyword::use_diffuse_transmission,
        material_keyword::use_diffuse_transmission_map,
        material_keyword::use_diffuse_transmission_color_map,
        material_keyword::order_independent,
    };

    // The engine's keywords keep to bits 0 to 32, below a template's own,
    // which start at bit 33 (@ref template_keyword_bit); bit 32 is the last
    // of them.
    static_assert(
        []
        {
            for (const material_keyword keyword : all_material_keywords)
            {
                if (keyword_bit(keyword) >= (uint64_t{1} << 33))
                {
                    return false;
                }
            }
            return material_keyword_count <= 33;
        }(),
        "the engine's material keywords keep to bits 0 to 32");

    // The preprocessor symbol @p keyword defines (@c "USE_ALBEDO_MAP", ...).
    constexpr const char* keyword_define(material_keyword keyword)
    {
        switch (keyword)
        {
        case material_keyword::use_albedo_map:
            return "USE_ALBEDO_MAP";
        case material_keyword::use_normal_map:
            return "USE_NORMAL_MAP";
        case material_keyword::use_metallic_map:
            return "USE_METALLIC_MAP";
        case material_keyword::use_roughness_map:
            return "USE_ROUGHNESS_MAP";
        case material_keyword::use_emissive_map:
            return "USE_EMISSIVE_MAP";
        case material_keyword::use_occlusion_map:
            return "USE_OCCLUSION_MAP";
        case material_keyword::use_orm_map:
            return "USE_ORM_MAP";
        case material_keyword::has_tangents:
            return "HAS_TANGENTS";
        case material_keyword::wireframe:
            return "WIREFRAME";
        case material_keyword::skinned:
            return "SKINNED";
        case material_keyword::no_fog:
            return "NO_FOG";
        case material_keyword::alpha_test:
            return "ALPHA_TEST";
        case material_keyword::instanced:
            return "INSTANCED";
        case material_keyword::use_specular_map:
            return "USE_SPECULAR_MAP";
        case material_keyword::use_specular_color_map:
            return "USE_SPECULAR_COLOR_MAP";
        case material_keyword::use_clearcoat:
            return "USE_CLEARCOAT";
        case material_keyword::use_clearcoat_map:
            return "USE_CLEARCOAT_MAP";
        case material_keyword::use_clearcoat_roughness_map:
            return "USE_CLEARCOAT_ROUGHNESS_MAP";
        case material_keyword::use_clearcoat_normal_map:
            return "USE_CLEARCOAT_NORMAL_MAP";
        case material_keyword::use_sheen:
            return "USE_SHEEN";
        case material_keyword::use_sheen_color_map:
            return "USE_SHEEN_COLOR_MAP";
        case material_keyword::use_sheen_roughness_map:
            return "USE_SHEEN_ROUGHNESS_MAP";
        case material_keyword::use_anisotropy:
            return "USE_ANISOTROPY";
        case material_keyword::use_anisotropy_map:
            return "USE_ANISOTROPY_MAP";
        case material_keyword::use_subsurface:
            return "USE_SUBSURFACE";
        case material_keyword::use_transmission:
            return "USE_TRANSMISSION";
        case material_keyword::use_transmission_map:
            return "USE_TRANSMISSION_MAP";
        case material_keyword::use_volume:
            return "USE_VOLUME";
        case material_keyword::use_thickness_map:
            return "USE_THICKNESS_MAP";
        case material_keyword::use_diffuse_transmission:
            return "USE_DIFFUSE_TRANSMISSION";
        case material_keyword::use_diffuse_transmission_map:
            return "USE_DIFFUSE_TRANSMISSION_MAP";
        case material_keyword::use_diffuse_transmission_color_map:
            return "USE_DIFFUSE_TRANSMISSION_COLOR_MAP";
        case material_keyword::order_independent:
            return "ORDER_INDEPENDENT";
        }
        return "";
    }

    // The defines for every keyword set in @p mask, in bit order,
    // appended to @p base (a template's fixed defines). Each is a flag
    // (empty value), so a shader tests it with @c #ifdef.
    ALPHA_API gpu::shader_defines keyword_defines(uint64_t mask, const gpu::shader_defines& base = {});

    // The define a shadow caster's stages are compiled with to cast a
    // translucent shadow of @p mode (@c shaders/include/translucent_shadow.hlsli),
    // appended to @p base: @c AE_SHADOW_DITHER for @c dithered,
    // @c AE_SHADOW_COLOR for @c colored, none for @c opaque.
    ALPHA_API gpu::shader_defines translucent_shadow_defines(translucent_shadow_mode mode,
                                                             const gpu::shader_defines& base = {});

    // Names one pipeline of a @ref material_template: the keyword set
    // the shaders were compiled with plus every piece of fixed-function
    // state the pipeline bakes. Two instances whose params and keywords
    // produce the same key share one pipeline object.
    struct ALPHA_API pipeline_variant_key
    {
        uint64_t keywords{0};
        blend_mode blending{blend_mode::none};
        gpu::cull_mode cull{gpu::cull_mode::back};
        gpu::front_face front{gpu::front_face::counter_clockwise};
        gpu::polygon_mode polygon{gpu::polygon_mode::fill};
        bool depth_test{true};
        bool depth_write{true};

        // The depth comparison while @c depth_test is on. Never chosen by
        // @ref material_params: every key @ref make_pipeline_variant_key
        // builds compares with @ref view_depth_compare, and only the depth
        // pre-pass twins (@ref depth_prepassed_variant) and the surface
        // cache's captures (@ref surface_capture_variant) ask for another
        // one.
        gpu::compare_function depth_compare{view_depth_compare};

        // The pipeline has no fragment stage: the variant's vertex shader
        // alone rasterizes depth into a depth-only target. Set only on the
        // depth pre-pass twin (@ref depth_prepass_variant), which draws the
        // same vertex module as the colour variant so both pass the same
        // depth for every fragment.
        bool depth_only{false};

        // The depth pre-pass twin draws the surface target beside the
        // depth (passes/surface_target.hpp): set only with @c depth_only
        // (@ref surface_prepass_variant). A template that writes the target
        // (@c material_template_descriptor::surface_prepass) then has a
        // fragment stage, its own compiled with @c AE_SURFACE_PREPASS; any
        // other keeps none and writes no colour, leaving the target's clear
        // value where it draws.
        bool surface{false};

        // The pipeline is the template's mesh variant: its vertex shader
        // built as the mesh stage of a mesh pipeline
        // (@ref material_template::mesh_variants), which draws the
        // clusters the GPU culling kept (see @ref material::mesh_pipeline).
        bool mesh{false};

        // The pipeline captures a surface card into the surface cache's
        // atlas (lighting/surface_cache.hpp, @ref surface_capture_variant):
        // the template's fragment stage compiled with @c AE_SURFACE_CAPTURE
        // writes the surface's albedo, normal and depth and emission into
        // the atlas's three targets (@ref surface_capture_attachments).
        bool capture{false};

        // The pipeline draws a wireframe as a line list over the edges of
        // its draw's triangles (@ref edges_variant), on a device that
        // rasterizes no polygon as lines (wireframe_edges.hpp); meaningful
        // only with @c polygon line, which @ref pack leaves out of its word
        // while @c edges is set (@ref edges_variant asserts the pair). A draw
        // asks for it only when it has those edges, so every other draw of a
        // wireframe keeps the triangle list.
        bool edges{false};

        // The key as one 64-bit word: the keyword mask in the low 49
        // bits (the engine's and a template's own keywords, which never
        // reach the free bits above them), the fixed-function fields
        // packed above it. Unique per distinct key, so it serves as the
        // cache's hash key directly.
        uint64_t pack() const;

        friend bool operator==(const pipeline_variant_key& a, const pipeline_variant_key& b) = default;
    };

    // Builds the key for @p params and the instance's @p keywords, drawing
    // with @p front as the front-facing winding. Folds @c transparent
    // into @c blending (opaque reads as @c none) and forces @c depth_write
    // off regardless of the param, @c double_sided into the cull mode,
    // @c wireframe into both the polygon mode and the @c WIREFRAME
    // keyword, a cleared @c fog into the @c NO_FOG keyword, and
    // @c order_independent on a transparent surface into the
    // @c ORDER_INDEPENDENT keyword, with @c blending normalised to @c none
    // (the targets' own blend state applies, @ref order_independent_blend_state).
    // @c opacity does not take part: it lives in the parameter block, not
    // the pipeline. The key compares depth with @ref view_depth_compare
    // and has a fragment stage.
    ALPHA_API pipeline_variant_key make_pipeline_variant_key(
        const material_params& params, uint64_t keywords, gpu::front_face front = gpu::front_face::counter_clockwise);

    // The depth comparison the scene pass draws depth pre-passed geometry
    // with. @ref view_depth_compare_equal rather than @c equal: the
    // pre-pass and the scene pass run the same vertex module with an
    // invariant @c gl_Position, so a surface's own fragments compare equal
    // and pass either way, and anything behind the nearest surface fails
    // either way; it only differs where a fragment would come out nearer
    // than the stored depth, where it still shades the surface instead of
    // leaving a hole.
    constexpr gpu::compare_function depth_prepassed_compare = view_depth_compare_equal;

    // The depth pre-pass twin of @p key: the same keywords (so the same
    // vertex module and vertex layout), cull mode, front face and polygon
    // mode, but @c depth_only, depth-tested with @ref view_depth_compare
    // and written, and with no blending (there is no colour attachment to
    // blend into).
    ALPHA_API pipeline_variant_key depth_prepass_variant(const pipeline_variant_key& key);

    // The twin of @p key that draws its wireframe as a line list over a
    // draw's edges (@c pipeline_variant_key::edges).
    ALPHA_API pipeline_variant_key edges_variant(const pipeline_variant_key& key);

    // The depth pre-pass twin of @p key that also draws the surface target:
    // @ref depth_prepass_variant with @c surface set.
    ALPHA_API pipeline_variant_key surface_prepass_variant(const pipeline_variant_key& key);

    // The surface cache's capture twin of @p key: the same keywords (so the
    // same vertex module and layout) and polygon mode, opaque, both faces
    // drawn, depth-tested and written, with @c capture set. A card is
    // projected with its own depth, 0 at the side it is captured from
    // (surface_cache_plan.hpp), so it compares with @c less.
    ALPHA_API pipeline_variant_key surface_capture_variant(const pipeline_variant_key& key);

    // The formats of the surface cache's atlas a capture draws into:
    // albedo and coverage (rgba8), the normal and depth (rgba16f) and the
    // emission (rgba16f), over a depth24 depth.
    ALPHA_API gpu::attachment_formats surface_capture_attachments();

    // The scene-pass twin of @p key for geometry the depth pre-pass has
    // already laid down: the same state with depth writes off and the
    // comparison relaxed to @ref depth_prepassed_compare, so each fragment
    // passes only where its surface is the nearest one the pre-pass
    // stored, and shades exactly once.
    ALPHA_API pipeline_variant_key depth_prepassed_variant(const pipeline_variant_key& key);

    // Fixed-function state for a key. Depth is encoded once: the test is
    // enabled or not, and the comparison is the key's @c depth_compare
    // (@ref view_depth_compare for every key a material's params produce).
    // Blend maps each preset onto its factors — @c normal is src_alpha /
    // one_minus_src_alpha, @c additive src_alpha / one, @c subtractive
    // src_alpha / one with @c reverse_subtract (destination minus the
    // alpha-weighted source, the mirror of additive), @c multiply zero /
    // src_color. The rasterizer takes the key's cull, front face and
    // polygon mode verbatim.
    ALPHA_API gpu::depth_state to_depth_state(const pipeline_variant_key& key);
    ALPHA_API gpu::blend_state to_blend_state(blend_mode mode);
    ALPHA_API gpu::rasterizer_state to_rasterizer_state(const pipeline_variant_key& key);

    // Whether @p key draws into the order-independent transparency targets
    // (its keywords carry @c ORDER_INDEPENDENT and it has a fragment stage).
    ALPHA_API bool draws_order_independent(const pipeline_variant_key& key);

    // The formats of the order-independent transparency targets: the
    // accumulation of the surfaces' weighted, premultiplied colour (rgb) and
    // weighted opacity (a), and the sum of their optical depths, whose
    // exponential is the product of their transparencies.
    inline constexpr gpu::texture_format order_independent_accumulation_format = gpu::texture_format::rgba16_float;
    inline constexpr gpu::texture_format order_independent_optical_depth_format = gpu::texture_format::r16_float;

    // The blend state of both targets, which add up what each surface
    // writes (one, one), so the variant needs no independent blending.
    ALPHA_API gpu::blend_state order_independent_blend_state();

    // The attachments an order-independent variant draws into: the two
    // targets, then the scene depth of @p depth_format, which it tests
    // against without writing.
    ALPHA_API gpu::attachment_formats order_independent_attachments(gpu::texture_format depth_format);
} // namespace rendering_engine
