// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <assets/gltf_importer.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/resources/gltf_model.hpp>

using rendering_engine::gltf_material_params;
using rendering_engine::make_pipeline_variant_key;
using rendering_engine::material_params;

TEST_CASE("gltf material: an opaque single-sided material keeps the default parameters")
{
    const material_params params = gltf_material_params(assets::gltf_material{});
    CHECK_FALSE(params.transparent);
    CHECK_FALSE(params.double_sided);
    CHECK(make_pipeline_variant_key(params, 0).cull == rendering_engine::gpu::cull_mode::back);
}

TEST_CASE("gltf material: a double-sided material is not back-face culled")
{
    assets::gltf_material description{};
    description.double_sided = true;
    const material_params params = gltf_material_params(description);
    CHECK(params.double_sided);
    CHECK(make_pipeline_variant_key(params, 0).cull == rendering_engine::gpu::cull_mode::none);
}

TEST_CASE("gltf material: BLEND draws in the transparent queue with straight alpha")
{
    assets::gltf_material description{};
    description.alpha_mode = assets::gltf_alpha_mode::blend;
    const material_params params = gltf_material_params(description);
    CHECK(params.transparent);
    CHECK(params.blending == rendering_engine::blend_mode::normal);
    const auto key = make_pipeline_variant_key(params, 0);
    CHECK(key.blending == rendering_engine::blend_mode::normal);
    CHECK_FALSE(key.depth_write);
}

TEST_CASE("gltf material: MASK stays opaque (the cut-out is the standard material's alpha test)")
{
    assets::gltf_material description{};
    description.alpha_mode = assets::gltf_alpha_mode::mask;
    const material_params params = gltf_material_params(description);
    CHECK_FALSE(params.transparent);
    CHECK(make_pipeline_variant_key(params, 0).depth_write);
}
