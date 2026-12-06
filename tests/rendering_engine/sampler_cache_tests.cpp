// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/sampler_cache.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>

namespace gpu = rendering_engine::gpu;

namespace
{
    // A stand-in for a backend: hands out increasing native handles and
    // counts how many it created and destroyed.
    struct fake_backend
    {
        uint64_t next{1};
        int created{0};
        std::vector<uint64_t> destroyed;

        uint64_t create(const gpu::sampler_descriptor&)
        {
            ++created;
            return next++;
        }
    };

    gpu::sampler_descriptor normalized(const gpu::sampler_descriptor& descriptor)
    {
        return gpu::normalize_sampler(descriptor, true, 16.0f);
    }
} // namespace

TEST_CASE("sampler cache: equal descriptors hash equal and differing ones compare unequal")
{
    gpu::sampler_descriptor a{};
    gpu::sampler_descriptor b{};
    CHECK(a == b);
    CHECK(gpu::hash_sampler(a) == gpu::hash_sampler(b));

    b.address_u = gpu::address_mode::clamp_edge;
    CHECK_FALSE(a == b);
    CHECK(gpu::hash_sampler(a) != gpu::hash_sampler(b));

    gpu::sampler_descriptor c{};
    c.lod_bias = -0.0f;
    CHECK(a == c);
    CHECK(gpu::hash_sampler(a) == gpu::hash_sampler(c));
}

TEST_CASE("sampler cache: normalization folds states that build the same sampler")
{
    gpu::sampler_descriptor base{};

    SUBCASE("anisotropy is clamped to the device and dropped without the feature")
    {
        gpu::sampler_descriptor wide = base;
        wide.max_anisotropy = 64.0f;
        CHECK(gpu::normalize_sampler(wide, true, 16.0f).max_anisotropy == 16.0f);
        CHECK(gpu::normalize_sampler(wide, false, 16.0f) == gpu::normalize_sampler(base, false, 16.0f));
    }
    SUBCASE("a sampler without a mip filter reads level 0 whatever its LOD clamp")
    {
        gpu::sampler_descriptor clamped = base;
        clamped.lod_min_clamp = 2.0f;
        clamped.lod_max_clamp = 4.0f;
        CHECK(normalized(clamped) == normalized(base));
        CHECK(normalized(base).lod_max_clamp == 0.0f);

        gpu::sampler_descriptor biased = base;
        biased.lod_bias = 0.5f;
        CHECK_FALSE(normalized(biased) == normalized(base));
    }
    SUBCASE("the LOD clamp matters once the chain is sampled")
    {
        gpu::sampler_descriptor chain = base;
        chain.mipmap = gpu::mipmap_mode::linear;
        gpu::sampler_descriptor clamped = chain;
        clamped.lod_max_clamp = 4.0f;
        CHECK_FALSE(normalized(clamped) == normalized(chain));
    }
    SUBCASE("the compare function is ignored while comparison is off")
    {
        gpu::sampler_descriptor other = base;
        other.compare = gpu::compare_function::greater;
        CHECK(normalized(other) == normalized(base));
        other.compare_enabled = true;
        CHECK_FALSE(normalized(other) == normalized(base));
    }
    SUBCASE("the border colour is ignored unless an axis clamps to the border")
    {
        gpu::sampler_descriptor white = base;
        white.border = gpu::border_color::opaque_white;
        CHECK(normalized(white) == normalized(base));
        white.address_v = gpu::address_mode::clamp_border;
        gpu::sampler_descriptor black = white;
        black.border = gpu::border_color::opaque_black;
        CHECK_FALSE(normalized(white) == normalized(black));
    }
}

TEST_CASE("sampler cache: a texture's sampler follows its filters, mip chain, anisotropy and lod bias")
{
    gpu::texture_descriptor texture{};
    texture.min_filter = gpu::filter_mode::nearest;
    texture.address_u = gpu::address_mode::clamp_edge;

    const gpu::sampler_descriptor single = gpu::texture_sampler_descriptor(texture, 1, 8.0f, -1.5f);
    CHECK(single.min_filter == gpu::filter_mode::nearest);
    CHECK(single.address_u == gpu::address_mode::clamp_edge);
    CHECK(single.mipmap == gpu::mipmap_mode::none);
    CHECK(single.max_anisotropy == 1.0f);
    CHECK(single.lod_bias == 0.0f);

    // A surface texture (anisotropic) takes the device's anisotropy and
    // level-of-detail bias; a render target or screen-space input neither.
    texture.mipmaps = true;
    texture.anisotropic = true;
    const gpu::sampler_descriptor chain = gpu::texture_sampler_descriptor(texture, 9, 8.0f, -1.5f);
    CHECK(chain.mipmap == gpu::mipmap_mode::linear);
    CHECK(chain.max_anisotropy == 8.0f);
    CHECK(chain.lod_bias == -1.5f);

    gpu::sampler_descriptor standalone{};
    standalone.min_filter = gpu::filter_mode::nearest;
    standalone.address_u = gpu::address_mode::clamp_edge;
    standalone.mipmap = gpu::mipmap_mode::linear;
    standalone.max_anisotropy = 8.0f;
    standalone.lod_bias = -1.5f;
    CHECK(normalized(chain) == normalized(standalone));
}

TEST_CASE("sampler cache: many textures with few sampling states create few samplers")
{
    fake_backend backend;
    gpu::sampler_cache cache;
    const auto create = [&](const gpu::sampler_descriptor& key) { return backend.create(key); };

    // A thousand textures over three sampling states: repeat, clamped,
    // and a mipmapped anisotropic surface map.
    std::vector<uint64_t> natives;
    for (int index = 0; index < 1000; ++index)
    {
        gpu::texture_descriptor texture{};
        uint32_t levels = 1;
        switch (index % 3)
        {
        case 0:
            break;
        case 1:
            texture.address_u = gpu::address_mode::clamp_edge;
            texture.address_v = gpu::address_mode::clamp_edge;
            break;
        default:
            texture.mipmaps = true;
            texture.anisotropic = true;
            levels = 10;
            break;
        }
        natives.push_back(
            cache.acquire(normalized(gpu::texture_sampler_descriptor(texture, levels, 16.0f, 0.0f)), create));
    }
    CHECK(cache.size() == 3);
    CHECK(backend.created == 3);
    CHECK(cache.requests() == 1000);
    CHECK(natives[0] == natives[3]);
    CHECK(natives[1] == natives[4]);
    CHECK(natives[0] != natives[1]);

    cache.clear([&](uint64_t native) { backend.destroyed.push_back(native); });
    CHECK(backend.destroyed.size() == 3);
    CHECK(cache.size() == 0);
}

TEST_CASE("sampler cache: a failed creation is not cached")
{
    gpu::sampler_cache cache;
    int attempts = 0;
    const auto failing = [&](const gpu::sampler_descriptor&) -> uint64_t
    {
        ++attempts;
        return 0;
    };
    CHECK(cache.acquire(gpu::sampler_descriptor{}, failing) == 0);
    CHECK(cache.acquire(gpu::sampler_descriptor{}, failing) == 0);
    CHECK(attempts == 2);
    CHECK(cache.size() == 0);
}

TEST_CASE("binding model: a texture's sampler binding sits past every slot number")
{
    CHECK(gpu::sampler_binding(0) == gpu::sampler_binding_offset);
    CHECK(gpu::sampler_binding(gpu::max_binding_number - 1) >= gpu::max_binding_number);
    // Bindings 0 to 63 for the slots, 64 to 127 for their samplers.
    CHECK(gpu::max_binding_number == 64);
    CHECK(gpu::sampler_binding(gpu::max_binding_number - 1) == 127);
    CHECK(gpu::shader_bindings::sampler_offset == gpu::sampler_binding_offset);
    CHECK(gpu::shader_bindings::volumetric_fog_depth < gpu::max_binding_number);
}
