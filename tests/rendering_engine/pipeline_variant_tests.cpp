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

TEST_CASE("a template's own keyword above bit 32 keeps its bit through the variant key")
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
