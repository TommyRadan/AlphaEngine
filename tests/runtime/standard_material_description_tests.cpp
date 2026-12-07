// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <variant>

#include <core/math/vec3.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene_assets.hpp>

// The standard material as a scene file describes it: its dielectric
// specular among its fields, with the defaults that render as before.

TEST_CASE("standard material description: the index of refraction and the specular factor and colour are fields")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    const runtime::standard_material_description description;
    CHECK(description.ior == 1.5f);
    CHECK(description.specular_factor == 1.0f);
    CHECK(description.specular_color.x == 1.0f);

    const runtime::field_info* ior = type->find_field("ior");
    REQUIRE(ior != nullptr);
    const runtime::field_value ior_value = ior->get(&description);
    REQUIRE(std::holds_alternative<float>(ior_value));
    CHECK(std::get<float>(ior_value) == 1.5f);

    const runtime::field_info* factor = type->find_field("specular_factor");
    REQUIRE(factor != nullptr);
    runtime::standard_material_description changed;
    CHECK(factor->set(&changed, runtime::field_value{0.25f}, nullptr));
    CHECK(changed.specular_factor == 0.25f);

    const runtime::field_info* color = type->find_field("specular_color");
    REQUIRE(color != nullptr);
    CHECK(color->set(&changed, runtime::field_value{core::math::vec3{1.0f, 0.5f, 2.0f}}, nullptr));
    CHECK(changed.specular_color.z == 2.0f);
}

TEST_CASE("standard material description: the clear coat's factor and roughness are fields, without a coat by default")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    const runtime::standard_material_description description;
    CHECK(description.clearcoat_factor == 0.0f);
    CHECK(description.clearcoat_roughness == 0.0f);
    for (const char* name : {"clearcoat_factor", "clearcoat_roughness"})
    {
        CAPTURE(name);
        const runtime::field_info* field = type->find_field(name);
        REQUIRE(field != nullptr);
        runtime::standard_material_description changed;
        CHECK(field->set(&changed, runtime::field_value{0.5f}, nullptr));
        const runtime::field_value value = field->get(&changed);
        REQUIRE(std::holds_alternative<float>(value));
        CHECK(std::get<float>(value) == 0.5f);
    }
}

TEST_CASE("standard material description: the sheen's colour and roughness are fields, without a sheen by default")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    const runtime::standard_material_description description;
    CHECK(description.sheen_color.x == 0.0f);
    CHECK(description.sheen_color.y == 0.0f);
    CHECK(description.sheen_color.z == 0.0f);
    CHECK(description.sheen_roughness == 0.0f);

    runtime::standard_material_description changed;
    const runtime::field_info* color = type->find_field("sheen_color");
    REQUIRE(color != nullptr);
    CHECK(color->set(&changed, runtime::field_value{core::math::vec3{0.9f, 0.2f, 0.3f}}, nullptr));
    CHECK(changed.sheen_color.y == 0.2f);
    const runtime::field_info* roughness = type->find_field("sheen_roughness");
    REQUIRE(roughness != nullptr);
    CHECK(roughness->set(&changed, runtime::field_value{0.6f}, nullptr));
    const runtime::field_value value = roughness->get(&changed);
    REQUIRE(std::holds_alternative<float>(value));
    CHECK(std::get<float>(value) == 0.6f);
}

TEST_CASE(
    "standard material description: the anisotropy's strength and rotation are fields, without anisotropy by default")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    const runtime::standard_material_description description;
    CHECK(description.anisotropy_strength == 0.0f);
    CHECK(description.anisotropy_rotation == 0.0f);

    runtime::standard_material_description changed;
    const runtime::field_info* strength = type->find_field("anisotropy_strength");
    REQUIRE(strength != nullptr);
    CHECK(strength->set(&changed, runtime::field_value{0.7f}, nullptr));
    CHECK(changed.anisotropy_strength == 0.7f);
    const runtime::field_info* rotation = type->find_field("anisotropy_rotation");
    REQUIRE(rotation != nullptr);
    CHECK(rotation->set(&changed, runtime::field_value{1.25f}, nullptr));
    const runtime::field_value value = rotation->get(&changed);
    REQUIRE(std::holds_alternative<float>(value));
    CHECK(std::get<float>(value) == 1.25f);
}

TEST_CASE("standard material description: the scattering profile's colour and radius are fields, none by default")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    const runtime::standard_material_description description;
    CHECK(description.subsurface_color.x == 0.0f);
    CHECK(description.subsurface_radius == 0.0f);

    runtime::standard_material_description changed;
    const runtime::field_info* color = type->find_field("subsurface_color");
    REQUIRE(color != nullptr);
    CHECK(color->set(&changed, runtime::field_value{core::math::vec3{1.0f, 0.37f, 0.3f}}, nullptr));
    CHECK(changed.subsurface_color.y == 0.37f);
    const runtime::field_info* radius = type->find_field("subsurface_radius");
    REQUIRE(radius != nullptr);
    CHECK(radius->set(&changed, runtime::field_value{0.012f}, nullptr));
    const runtime::field_value value = radius->get(&changed);
    REQUIRE(std::holds_alternative<float>(value));
    CHECK(std::get<float>(value) == 0.012f);
}

TEST_CASE("standard material description: the specular and specular colour maps are texture fields")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    for (const char* name : {"specular_map", "specular_color_map"})
    {
        CAPTURE(name);
        const runtime::field_info* field = type->find_field(name);
        REQUIRE(field != nullptr);
        runtime::standard_material_description changed;
        CHECK(field->set(&changed, runtime::field_value{std::string{"textures/specular.png"}}, nullptr));
        const runtime::field_value value = field->get(&changed);
        REQUIRE(std::holds_alternative<std::string>(value));
        CHECK(std::get<std::string>(value) == "textures/specular.png");
    }
}

TEST_CASE("standard material description: the sheen's colour and roughness maps are texture fields")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    for (const char* name : {"sheen_color_map", "sheen_roughness_map"})
    {
        CAPTURE(name);
        const runtime::field_info* field = type->find_field(name);
        REQUIRE(field != nullptr);
        runtime::standard_material_description changed;
        CHECK(field->set(&changed, runtime::field_value{std::string{"textures/velvet.png"}}, nullptr));
        const runtime::field_value value = field->get(&changed);
        REQUIRE(std::holds_alternative<std::string>(value));
        CHECK(std::get<std::string>(value) == "textures/velvet.png");
    }
}

TEST_CASE("standard material description: the anisotropy's map is a texture field")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    const runtime::field_info* field = type->find_field("anisotropy_map");
    REQUIRE(field != nullptr);
    runtime::standard_material_description changed;
    CHECK(field->set(&changed, runtime::field_value{std::string{"textures/brushed.png"}}, nullptr));
    const runtime::field_value value = field->get(&changed);
    REQUIRE(std::holds_alternative<std::string>(value));
    CHECK(std::get<std::string>(value) == "textures/brushed.png");
}

TEST_CASE("standard material description: the transmission, the volume and the diffuse transmission are fields, off by "
          "default")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    const runtime::standard_material_description description;
    CHECK(description.transmission_factor == 0.0f);
    CHECK(description.thickness == 0.0f);
    CHECK(description.attenuation_distance == 0.0f);
    CHECK(description.attenuation_color.x == 1.0f);
    CHECK(description.diffuse_transmission_factor == 0.0f);
    CHECK(description.diffuse_transmission_color.y == 1.0f);
    for (const char* name : {"transmission_factor", "thickness", "attenuation_distance", "diffuse_transmission_factor"})
    {
        CAPTURE(name);
        const runtime::field_info* field = type->find_field(name);
        REQUIRE(field != nullptr);
        runtime::standard_material_description changed;
        CHECK(field->set(&changed, runtime::field_value{0.5f}, nullptr));
        const runtime::field_value value = field->get(&changed);
        REQUIRE(std::holds_alternative<float>(value));
        CHECK(std::get<float>(value) == 0.5f);
    }
    for (const char* name : {"attenuation_color", "diffuse_transmission_color"})
    {
        CAPTURE(name);
        const runtime::field_info* field = type->find_field(name);
        REQUIRE(field != nullptr);
        runtime::standard_material_description changed;
        CHECK(field->set(&changed, runtime::field_value{core::math::vec3{0.2f, 0.4f, 0.6f}}, nullptr));
        const runtime::field_value value = field->get(&changed);
        REQUIRE(std::holds_alternative<core::math::vec3>(value));
        CHECK(std::get<core::math::vec3>(value).z == 0.6f);
    }
}

TEST_CASE("standard material description: the transmission's, the volume's and the diffuse transmission's maps are "
          "texture fields")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"standard"});
    REQUIRE(type != nullptr);
    for (const char* name :
         {"transmission_map", "thickness_map", "diffuse_transmission_map", "diffuse_transmission_color_map"})
    {
        CAPTURE(name);
        const runtime::field_info* field = type->find_field(name);
        REQUIRE(field != nullptr);
        runtime::standard_material_description changed;
        CHECK(field->set(&changed, runtime::field_value{std::string{"textures/glass.png"}}, nullptr));
        const runtime::field_value value = field->get(&changed);
        REQUIRE(std::holds_alternative<std::string>(value));
        CHECK(std::get<std::string>(value) == "textures/glass.png");
    }
}
