// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <deque>
#include <memory>
#include <vector>

#include <assets/ies_profile.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/lighting/light.hpp>
#include <rendering_engine/lighting/light_profiles.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/lighting/packed_lights.hpp>
#include <rendering_engine/render_proxies.hpp>

using rendering_engine::light_profile_layers;
using rendering_engine::light_proxy;
using rendering_engine::light_type;
namespace math = core::math;

namespace
{
    std::shared_ptr<const assets::ies_table> make_table(float peak)
    {
        auto table = std::make_shared<assets::ies_table>();
        table->peak_candela = peak;
        table->values.assign(static_cast<size_t>(table->width) * table->height, 1.0f);
        return table;
    }

    // The lights a test enables, kept at stable addresses.
    struct light_set
    {
        std::deque<light_proxy> storage;
        std::vector<const light_proxy*> enabled;

        light_proxy& add(light_type type, std::shared_ptr<const assets::ies_table> profile = nullptr)
        {
            light_proxy& light = storage.emplace_back();
            light.type = type;
            light.range = 10.0f;
            light.ies_profile = std::move(profile);
            enabled.push_back(&light);
            return light;
        }
    };
} // namespace

TEST_CASE("light profiles: each distinct table takes one layer, kept while a light names it")
{
    const auto first = make_table(1.0f);
    const auto second = make_table(2.0f);
    light_set lights;
    lights.add(light_type::spot, first);
    lights.add(light_type::point, second);
    lights.add(light_type::point, first);
    lights.add(light_type::point);

    light_profile_layers layers{4};
    layers.update(lights.enabled);
    CHECK(layers.used() == 2);
    REQUIRE(layers.added().size() == 2);
    CHECK(layers.added()[0].table == first);
    CHECK(layers.layer_of(first.get()) == 0);
    CHECK(layers.layer_of(second.get()) == 1);
    CHECK(layers.layer_of(nullptr) == -1);

    // Nothing new the next frame: nothing to upload, the layers kept.
    layers.update(lights.enabled);
    CHECK(layers.added().empty());
    CHECK(layers.layer_of(second.get()) == 1);

    // The first table's lights go; its layer frees and a new table takes it.
    const auto third = make_table(3.0f);
    light_set next;
    next.add(light_type::point, second);
    next.add(light_type::spot, third);
    layers.update(next.enabled);
    CHECK(layers.layer_of(first.get()) == -1);
    CHECK(layers.layer_of(second.get()) == 1);
    CHECK(layers.layer_of(third.get()) == 0);
    REQUIRE(layers.added().size() == 1);
    CHECK(layers.added()[0].layer == 0);
}

TEST_CASE("light profiles: a table past the capacity gets no layer")
{
    const auto first = make_table(1.0f);
    const auto second = make_table(2.0f);
    light_set lights;
    lights.add(light_type::point, first);
    lights.add(light_type::point, second);

    light_profile_layers layers{1};
    layers.update(lights.enabled);
    CHECK(layers.overflowed());
    CHECK(layers.layer_of(first.get()) == 0);
    CHECK(layers.layer_of(second.get()) == -1);
}

TEST_CASE("light profiles: the packing carries a light's layer and its frame")
{
    const auto table = make_table(1.0f);
    light_set lights;
    light_proxy& point = lights.add(light_type::point, table);
    point.direction = math::vec3{0.0f, 0.0f, -2.0f};
    point.tangent = math::vec3{1.0f, 0.0f, 1.0f};
    light_proxy& spot = lights.add(light_type::spot);
    spot.direction = math::vec3{1.0f, 0.0f, 0.0f};
    light_proxy& rect = lights.add(light_type::rect, table);
    rect.direction = math::vec3{0.0f, 0.0f, -1.0f};
    rect.tangent = math::vec3{1.0f, 0.0f, 0.0f};

    light_profile_layers layers{4};
    layers.update(lights.enabled);
    rendering_engine::view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);
    rendering_engine::gpu_lights block{};
    std::vector<rendering_engine::gpu_local_light> local;
    rendering_engine::pack_lights(selected, block, local, &layers);
    REQUIRE(local.size() == 3);

    // The point light: its layer, its nadir normalised and its tangent
    // made square to it.
    CHECK(local[0].profile[3] == 0.0f);
    CHECK(local[0].direction[2] == doctest::Approx(-1.0f));
    CHECK(local[0].profile[0] == doctest::Approx(1.0f));
    CHECK(local[0].profile[2] == doctest::Approx(0.0f));
    // The spot light names no profile, and an area light takes none.
    CHECK(local[1].profile[3] == -1.0f);
    CHECK(local[2].profile[3] == -1.0f);

    // Without the layers no light takes a profile.
    rendering_engine::pack_lights(selected, block, local);
    CHECK(local[0].profile[3] == -1.0f);
    CHECK(local[0].direction[2] == 0.0f);
}

TEST_CASE("light profiles: a point light takes its node's forward and side axes")
{
    light_proxy point{};
    point.type = light_type::point;
    // A node turned so its +X points down and its +Y along +X.
    math::mat4 world{1.0f};
    world.m[0] = 0.0f;
    world.m[2] = -1.0f;
    world.m[4] = 1.0f;
    world.m[5] = 0.0f;
    world.m[8] = 0.0f;
    world.m[9] = -1.0f;
    world.m[10] = 0.0f;
    world.m[12] = 3.0f;
    rendering_engine::place_light(world, point);
    CHECK(point.position.x == doctest::Approx(3.0f));
    CHECK(point.direction.z == doctest::Approx(-1.0f));
    CHECK(point.tangent.x == doctest::Approx(1.0f));
}
