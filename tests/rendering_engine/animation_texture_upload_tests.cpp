// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <assets/animation_texture.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/resources/texture_upload.hpp>

TEST_CASE("animation texture upload: a baked texture becomes one RGBA32F texture of its size, and a short one none")
{
    rendering_engine::gpu::backend::null::null_device device;

    assets::animation_texture texture;
    texture.width = 6;
    texture.height = 4;
    texture.entries = 2;
    texture.texels.assign(static_cast<std::size_t>(texture.width) * texture.height * 4u, 0.5f);

    const rendering_engine::uploaded_texture uploaded =
        rendering_engine::upload_animation_texture(device, texture, "animation texture test");
    REQUIRE(uploaded.texture.valid());
    CHECK(uploaded.format == rendering_engine::gpu::texture_format::rgba32_float);
    CHECK(uploaded.width == 6);
    CHECK(uploaded.height == 4);
    CHECK(device.texture_count() == 1);

    texture.texels.pop_back();
    const rendering_engine::uploaded_texture refused =
        rendering_engine::upload_animation_texture(device, texture, "animation texture test");
    CHECK_FALSE(refused.texture.valid());
    CHECK(device.texture_count() == 1);

    device.destroy(uploaded.texture);
    CHECK(device.texture_count() == 0);
}
