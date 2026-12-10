// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>

#include <core/math/math.hpp>

using core::math::dmat4;
using core::math::dvec3;
using core::math::mat4;
using core::math::vec3;

TEST_CASE("dvec3 widens a vec3 exactly and narrows to the nearest float")
{
    const vec3 small{1.5f, -2.25f, 0.1f};
    const dvec3 wide = small;
    CHECK(wide.x == 1.5);
    CHECK(wide.y == -2.25);
    CHECK(wide.z == static_cast<double>(0.1f));

    const dvec3 far{100000.0001, 0.0, -3.0};
    const vec3 narrowed = far;
    CHECK(narrowed.x == static_cast<float>(100000.0001));
    CHECK(narrowed.z == -3.0f);
}

TEST_CASE("dvec3 arithmetic mixes with vec3 in doubles")
{
    const dvec3 position{100000.0, 0.0, 0.0};
    const vec3 offset{0.0001f, 1.0f, 2.0f};
    const dvec3 sum = position + offset;
    CHECK(sum.x == 100000.0 + static_cast<double>(0.0001f));
    CHECK(sum.y == 1.0);

    const dvec3 back = sum - offset;
    CHECK(back == position);

    CHECK((position * 2.0f).x == 200000.0);
    CHECK((position * 2).x == 200000.0);
    CHECK((0.5 * position).x == 50000.0);
    CHECK((position / 4.0).x == 25000.0);

    CHECK(core::math::dot(dvec3{1.0, 2.0, 3.0}, dvec3{4.0, 5.0, 6.0}) == 32.0);
    CHECK(core::math::cross(dvec3{1.0, 0.0, 0.0}, dvec3{0.0, 1.0, 0.0}) == dvec3{0.0, 0.0, 1.0});
    CHECK(core::math::length(dvec3{3.0, 4.0, 0.0}) == 5.0);
    CHECK(core::math::distance(position, vec3{}) == 100000.0);
    CHECK(core::math::lerp(dvec3{0.0}, dvec3{10.0}, 0.25).y == 2.5);
}

TEST_CASE("relative_to keeps a far position's precision as a float offset")
{
    const dvec3 position{100000.0001, 100000.0002, 0.0};
    const dvec3 origin{100000.0, 100000.0, 0.0};
    const vec3 offset = core::math::relative_to(position, origin);
    CHECK(std::abs(offset.x - 0.0001f) < 1e-9f);
    CHECK(std::abs(offset.y - 0.0002f) < 1e-9f);

    // Narrowing the position itself loses the tenth of a millimetre.
    const vec3 narrowed = position;
    CHECK(narrowed.x == 100000.0f);
}

TEST_CASE("dmat4 composes three translations 100 km out to within 0.1 mm")
{
    const dmat4 grandparent = core::math::translate(dvec3{99000.0, 100000.0, 0.0});
    const dmat4 parent = core::math::compose(dvec3{900.0, 0.0, 0.0}, core::math::quat{}, vec3{1.0f});
    const dmat4 child = core::math::compose(dvec3{99.9999, 0.0001, 0.0}, core::math::quat{}, vec3{1.0f});
    const dmat4 world = grandparent * parent * child;

    const dvec3 position = core::math::get_translation(world);
    CHECK(std::abs(position.x - 99999.9999) < 1e-4);
    CHECK(std::abs(position.y - 100000.0001) < 1e-4);
    CHECK(core::math::transform_point(world, dvec3{}) == position);

    // The same matrix relative to a nearby origin is a precise float matrix.
    const mat4 relative = core::math::relative_to(world, dvec3{100000.0, 100000.0, 0.0});
    CHECK(std::abs(relative.m[12] - -0.0001f) < 1e-6f);
    CHECK(std::abs(relative.m[13] - 0.0001f) < 1e-6f);
}

TEST_CASE("dmat4 matches the float path near the origin")
{
    const core::math::quat rotation = core::math::quat_from_euler(vec3{0.3f, -0.2f, 1.1f});
    const vec3 scale{2.0f, 0.5f, 1.25f};
    const vec3 translation{1.5f, -3.0f, 0.75f};

    const mat4 float_matrix =
        core::math::translate(translation) * core::math::to_mat4(rotation) * core::math::scale(scale);
    const dmat4 double_matrix = core::math::compose(translation, rotation, scale);
    CHECK(mat4{double_matrix} == float_matrix);
    CHECK(core::math::relative_to(double_matrix, dvec3{}) == float_matrix);

    const dmat4 product = double_matrix * float_matrix;
    const dmat4 identity = core::math::inverse(double_matrix) * double_matrix;
    for (int column = 0; column < 4; ++column)
    {
        for (int row = 0; row < 4; ++row)
        {
            CHECK(std::abs(identity.m[column * 4 + row] - (column == row ? 1.0 : 0.0)) < 1e-12);
        }
    }
    const core::math::vec4 point = product * core::math::vec4{0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(point.w == 1.0f);
}
