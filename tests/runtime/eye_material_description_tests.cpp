// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <string_view>
#include <variant>

#include <core/math/vec3.hpp>
#include <rendering_engine/materials/eye_material.hpp>
#include <runtime/reflection.hpp>

// The eye and its occlusion shell as a scene file and a script describe
// them: the look's settings, by name, and the maps as texture references.

TEST_CASE("eye material description: every setting of the look is a field, at the look's default")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"eye"});
    REQUIRE(type != nullptr);
    const std::shared_ptr<void> description = type->create();
    REQUIRE(description != nullptr);
    const rendering_engine::eye_look defaults{};
    for (const std::string_view name : rendering_engine::eye_look_setting_names())
    {
        CAPTURE(name);
        const runtime::field_info* field = type->find_field(name);
        REQUIRE(field != nullptr);
        const runtime::field_value value = field->get(description.get());
        const core::math::vec4 expected = *rendering_engine::eye_look_setting(defaults, name);
        if (rendering_engine::eye_look_setting_width(name) == 1)
        {
            REQUIRE(std::holds_alternative<float>(value));
            CHECK(std::get<float>(value) == expected.x);
            CHECK(field->set(description.get(), runtime::field_value{0.125f}, nullptr));
            CHECK(std::get<float>(field->get(description.get())) == 0.125f);
        }
        else
        {
            REQUIRE(std::holds_alternative<core::math::vec3>(value));
            CHECK(std::get<core::math::vec3>(value).y == expected.y);
            CHECK(field->set(description.get(), runtime::field_value{core::math::vec3{0.1f, 0.2f, 0.3f}}, nullptr));
            CHECK(std::get<core::math::vec3>(field->get(description.get())).z == 0.3f);
        }
    }
    for (const char* map : {"iris_map", "sclera_map"})
    {
        CAPTURE(map);
        const runtime::field_info* field = type->find_field(map);
        REQUIRE(field != nullptr);
        CHECK(field->asset_type == "texture");
    }
}

TEST_CASE("eye material description: the occlusion shell's look and map are fields")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"eye_occlusion"});
    REQUIRE(type != nullptr);
    const std::shared_ptr<void> description = type->create();
    const rendering_engine::eye_occlusion_look defaults{};
    const runtime::field_info* strength = type->find_field("strength");
    REQUIRE(strength != nullptr);
    CHECK(std::get<float>(strength->get(description.get())) == defaults.strength);
    for (const char* name : {"lid_extent", "corner_extent", "falloff"})
    {
        CAPTURE(name);
        const runtime::field_info* field = type->find_field(name);
        REQUIRE(field != nullptr);
        CHECK(field->set(description.get(), runtime::field_value{0.5f}, nullptr));
        CHECK(std::get<float>(field->get(description.get())) == 0.5f);
    }
    const runtime::field_info* map = type->find_field("occlusion_map");
    REQUIRE(map != nullptr);
    CHECK(map->asset_type == "texture");
}
