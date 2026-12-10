// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>

#include <rendering_engine/materials/material_parameters.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>

using rendering_engine::keyword_bit;
using rendering_engine::material_keyword;
using rendering_engine::material_params;
using rendering_engine::pipeline_variant_key;

TEST_CASE("the alpha-test keyword defines ALPHA_TEST")
{
    CHECK(std::string(rendering_engine::keyword_define(material_keyword::alpha_test)) == "ALPHA_TEST");

    const auto defines = rendering_engine::keyword_defines(keyword_bit(material_keyword::alpha_test));
    REQUIRE(defines.size() == 1);
    CHECK(defines[0].first == "ALPHA_TEST");
}

TEST_CASE("every material keyword has its own bit and define")
{
    uint64_t seen = 0;
    for (const material_keyword keyword : rendering_engine::all_material_keywords)
    {
        CHECK((seen & keyword_bit(keyword)) == 0);
        seen |= keyword_bit(keyword);
        CHECK(std::string(rendering_engine::keyword_define(keyword)).empty() == false);
    }
}

TEST_CASE("an alpha-tested variant keeps its keyword and the opaque state")
{
    const material_params params{};
    const pipeline_variant_key key =
        rendering_engine::make_pipeline_variant_key(params, keyword_bit(material_keyword::alpha_test));
    CHECK((key.keywords & keyword_bit(material_keyword::alpha_test)) != 0);
    CHECK(key.blending == rendering_engine::blend_mode::none);
    CHECK(key.depth_write);
    CHECK(key.cull == rendering_engine::gpu::cull_mode::back);

    // It names a different pipeline from the plain opaque variant.
    CHECK(key.pack() != rendering_engine::make_pipeline_variant_key(params, 0).pack());
}

TEST_CASE("a template's own keyword above the engine's keeps its bit through the variant key")
{
    namespace re = rendering_engine;
    const material_params params{};
    const uint64_t last = re::template_keyword_bit(re::max_template_keywords - 1);
    const uint64_t keywords = keyword_bit(material_keyword::alpha_test) | re::template_keyword_bit(0) | last;
    const pipeline_variant_key key = re::make_pipeline_variant_key(params, keywords);
    CHECK(key.keywords == keywords);
    // The packed key keeps every keyword bit and tells each apart from the
    // others and from the fixed-function fields packed above them.
    CHECK((key.pack() & keywords) == keywords);
    const uint64_t base = re::make_pipeline_variant_key(params, 0).pack();
    CHECK(re::make_pipeline_variant_key(params, re::template_keyword_bit(0)).pack() != base);
    CHECK(re::make_pipeline_variant_key(params, last).pack() != base);
    CHECK(re::make_pipeline_variant_key(params, last).pack() !=
          re::make_pipeline_variant_key(params, re::template_keyword_bit(0)).pack());
    material_params double_sided{};
    double_sided.double_sided = true;
    CHECK(re::make_pipeline_variant_key(double_sided, last).pack() !=
          re::make_pipeline_variant_key(params, last).pack());
}

TEST_CASE("a double-sided material draws without culling")
{
    material_params params{};
    params.double_sided = true;
    CHECK(rendering_engine::make_pipeline_variant_key(params, 0).cull == rendering_engine::gpu::cull_mode::none);
}

TEST_CASE("a transparent material blends and does not write depth")
{
    material_params params{};
    params.transparent = true;
    const pipeline_variant_key key = rendering_engine::make_pipeline_variant_key(params, 0);
    CHECK(key.blending == rendering_engine::blend_mode::normal);
    CHECK_FALSE(key.depth_write);
}

TEST_CASE("an order-independent transparent material draws its own variant into the order-independent targets")
{
    material_params params{};
    params.transparent = true;
    params.order_independent = true;
    params.blending = rendering_engine::blend_mode::additive;
    const pipeline_variant_key key = rendering_engine::make_pipeline_variant_key(params, 0);
    CHECK((key.keywords & keyword_bit(material_keyword::order_independent)) != 0);
    CHECK(rendering_engine::draws_order_independent(key));
    // The targets' own blend states apply, whatever the preset.
    CHECK(key.blending == rendering_engine::blend_mode::none);
    CHECK_FALSE(key.depth_write);
    CHECK(key.depth_test);
    CHECK(std::string(rendering_engine::keyword_define(material_keyword::order_independent)) == "ORDER_INDEPENDENT");

    // Another preset builds the same variant.
    params.blending = rendering_engine::blend_mode::normal;
    CHECK(rendering_engine::make_pipeline_variant_key(params, 0) == key);

    // Its depth pre-pass twin has no fragment stage to write the targets.
    CHECK_FALSE(rendering_engine::draws_order_independent(rendering_engine::depth_prepass_variant(key)));
}

TEST_CASE("order-independent transparency asks nothing of an opaque material and follows the param")
{
    material_params params{};
    params.order_independent = true;
    const pipeline_variant_key opaque = rendering_engine::make_pipeline_variant_key(params, 0);
    CHECK_FALSE(rendering_engine::draws_order_independent(opaque));
    CHECK(opaque.blending == rendering_engine::blend_mode::none);
    CHECK(opaque.depth_write);

    // A caller's mask never sets the keyword: the param decides.
    params.transparent = true;
    params.order_independent = false;
    const pipeline_variant_key sorted =
        rendering_engine::make_pipeline_variant_key(params, keyword_bit(material_keyword::order_independent));
    CHECK_FALSE(rendering_engine::draws_order_independent(sorted));
    CHECK(sorted.blending == rendering_engine::blend_mode::normal);
}

TEST_CASE("the order-independent targets both add up what each surface writes")
{
    using rendering_engine::gpu::blend_factor;
    const rendering_engine::gpu::blend_state blend = rendering_engine::order_independent_blend_state();
    CHECK(blend.enabled);
    CHECK(blend.src == blend_factor::one);
    CHECK(blend.dst == blend_factor::one);
    CHECK(blend.op == rendering_engine::gpu::blend_op::add);

    const rendering_engine::gpu::attachment_formats formats =
        rendering_engine::order_independent_attachments(rendering_engine::gpu::texture_format::depth24);
    REQUIRE(formats.color_count == 2);
    CHECK(formats.color[0] == rendering_engine::order_independent_accumulation_format);
    CHECK(formats.color[1] == rendering_engine::order_independent_optical_depth_format);
    CHECK(formats.has_depth);
    CHECK(formats.depth == rendering_engine::gpu::texture_format::depth24);
}

TEST_CASE("the surface pre-pass twin is a depth pre-pass twin of a key of its own")
{
    material_params params{};
    params.double_sided = true;
    const pipeline_variant_key key =
        rendering_engine::make_pipeline_variant_key(params, keyword_bit(material_keyword::has_tangents));
    const pipeline_variant_key depth = rendering_engine::depth_prepass_variant(key);
    const pipeline_variant_key surface = rendering_engine::surface_prepass_variant(key);
    CHECK(surface.depth_only);
    CHECK(surface.surface);
    CHECK_FALSE(depth.surface);
    CHECK(surface.keywords == key.keywords);
    CHECK(surface.cull == depth.cull);
    CHECK(surface.depth_write);
    CHECK(surface.blending == rendering_engine::blend_mode::none);
    CHECK(surface.pack() != depth.pack());
    // The flag rides the blending bits a depth-only key leaves free, so no
    // key of the colour variants packs as it does.
    material_params transparent = params;
    transparent.transparent = true;
    transparent.blending = rendering_engine::blend_mode::additive;
    const pipeline_variant_key blended = rendering_engine::make_pipeline_variant_key(transparent, key.keywords);
    CHECK(blended.pack() != surface.pack());
    CHECK(rendering_engine::surface_prepass_variant(blended).pack() == surface.pack());
}
