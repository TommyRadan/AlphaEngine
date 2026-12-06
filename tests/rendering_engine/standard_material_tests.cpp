// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <rendering_engine/materials/standard_material.hpp>

// What the standard material works out without a device: the dielectric
// reflectance it hands the shader for an index of refraction, and the size
// of its record.

TEST_CASE("standard material: the dielectric reflectance of an index of refraction, exactly 0.04 at 1.5")
{
    using rendering_engine::standard_material;
    // The shader's constant of 0.04, bit for bit, at the default index.
    CHECK(standard_material::dielectric_f0(1.5f) == 0.04f);
    CHECK(standard_material::dielectric_f0(1.0f) == 0.0f);
    CHECK(standard_material::dielectric_f0(1.33f) == doctest::Approx(0.02006).epsilon(0.001));
    CHECK(standard_material::dielectric_f0(2.4f) == doctest::Approx(0.17).epsilon(0.001));
    CHECK(standard_material::dielectric_f0(1.6f) > standard_material::dielectric_f0(1.5f));
}

TEST_CASE("standard material: its record holds five parameter rows and the maps' indices")
{
    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::standard_material::template_descriptor({});
    CHECK(descriptor.material_record_size == 160);
}
