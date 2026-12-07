// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>

#include <core/math/math.hpp>
#include <core/math/transform.hpp>

namespace
{
    bool same_bits(const core::math::vec3& a, const core::math::vec3& b)
    {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }

    // The bit-exact checks below compare what the transform computes at run
    // time with what the test computes from the same input. Given a constant,
    // an optimising compiler folds the test's side at compile time with its own
    // correctly rounded maths, which can differ in the last bit from the run-time
    // library the transform calls; reading the input back through a volatile
    // keeps both sides at run time.
    float opaque(float value)
    {
        const volatile float copy = value;
        return copy;
    }

    core::math::vec3 opaque(const core::math::vec3& value)
    {
        return core::math::vec3{opaque(value.x), opaque(value.y), opaque(value.z)};
    }

    core::math::quat opaque(const core::math::quat& value)
    {
        return core::math::quat{opaque(value.w), opaque(value.x), opaque(value.y), opaque(value.z)};
    }
} // namespace

TEST_CASE("transform: the euler angles given to set_rotation read back unchanged")
{
    core::transform transform;
    const core::math::vec3 angles = opaque(core::math::vec3{0.25f, -1.5f, 3.0f});
    transform.set_rotation(angles);
    CHECK(same_bits(transform.get_rotation(), angles));
    CHECK(transform.get_quaternion().w == core::math::quat_from_euler(angles).w);
}

TEST_CASE("transform: every other orientation write reads back as the angles of its quaternion")
{
    const core::math::quat rotation = opaque(core::math::normalize(core::math::quat{0.9f, 0.1f, -0.3f, 0.2f}));

    core::transform by_quaternion;
    by_quaternion.set_quaternion(opaque(core::math::quat{1.8f, 0.2f, -0.6f, 0.4f}));
    CHECK(same_bits(by_quaternion.get_rotation(), core::math::euler_from_quat(by_quaternion.get_quaternion())));

    core::transform exact;
    exact.set_quaternion_exact(rotation);
    CHECK(same_bits(exact.get_rotation(), core::math::euler_from_quat(rotation)));

    core::transform by_pose;
    by_pose.set_trs(core::math::trs{core::math::vec3{1.0f, 2.0f, 3.0f}, rotation, core::math::vec3{1.0f}});
    CHECK(same_bits(by_pose.get_rotation(), core::math::euler_from_quat(by_pose.get_quaternion())));

    core::transform looking;
    looking.look_at(opaque(core::math::vec3{1.0f, 1.0f, 0.5f}));
    CHECK(same_bits(looking.get_rotation(), core::math::euler_from_quat(looking.get_quaternion())));
}

TEST_CASE("transform: the latest orientation write decides the euler angles")
{
    core::transform transform;
    const core::math::vec3 angles = opaque(core::math::vec3{0.5f, 0.25f, -0.75f});
    transform.set_rotation(angles);
    transform.set_quaternion(core::math::quat{});
    CHECK(same_bits(transform.get_rotation(), core::math::vec3{0.0f, 0.0f, 0.0f}));

    transform.set_rotation(angles);
    CHECK(same_bits(transform.get_rotation(), angles));

    // Read once, then changed again: the second read follows the change.
    const core::math::quat quarter_turn = core::math::quat_from_euler(opaque(core::math::vec3{0.0f, 0.0f, 1.5f}));
    transform.set_quaternion(quarter_turn);
    const core::math::vec3 first = transform.get_rotation();
    transform.set_quaternion(core::math::quat{});
    CHECK_FALSE(same_bits(transform.get_rotation(), first));
    CHECK(same_bits(transform.get_rotation(), core::math::vec3{0.0f, 0.0f, 0.0f}));
}

TEST_CASE("transform: a default transform has no rotation")
{
    const core::transform transform;
    CHECK(same_bits(transform.get_rotation(), core::math::vec3{0.0f, 0.0f, 0.0f}));
}

TEST_CASE("trs: a matrix made from a pose reads back as that pose")
{
    namespace math = core::math;
    const math::trs pose{math::vec3{1.0f, -2.0f, 3.5f},
                         math::normalize(math::quat_from_euler(math::vec3{0.3f, -1.1f, 2.4f})),
                         math::vec3{2.0f, 0.5f, 1.25f}};
    const math::trs read = math::to_trs(math::to_mat4(pose));
    CHECK(read.translation.x == doctest::Approx(1.0f));
    CHECK(read.translation.y == doctest::Approx(-2.0f));
    CHECK(read.translation.z == doctest::Approx(3.5f));
    CHECK(read.scale.x == doctest::Approx(2.0f));
    CHECK(read.scale.y == doctest::Approx(0.5f));
    CHECK(read.scale.z == doctest::Approx(1.25f));
    // q and -q are one rotation.
    CHECK(std::fabs(math::dot(read.rotation, pose.rotation)) == doctest::Approx(1.0f));
}

TEST_CASE("trs: a mirroring matrix folds its reflection into a negative X scale")
{
    namespace math = core::math;
    const math::quat turn = math::normalize(math::quat_from_euler(math::vec3{0.0f, 0.0f, 0.7f}));
    const math::mat4 mirrored = math::to_mat4(turn) * math::scale(math::vec3{1.0f, -1.0f, 1.0f});
    const math::trs read = math::to_trs(mirrored);
    CHECK(read.scale.x == doctest::Approx(-1.0f));
    CHECK(read.scale.y == doctest::Approx(1.0f));
    CHECK(read.scale.z == doctest::Approx(1.0f));
    // The pose rebuilds the matrix it came from.
    const math::mat4 rebuilt = math::to_mat4(read);
    for (int i = 0; i < 16; ++i)
    {
        CAPTURE(i);
        CHECK(rebuilt.m[i] == doctest::Approx(mirrored.m[i]).epsilon(1.0e-5));
    }
}

TEST_CASE("trs: a matrix with a collapsed axis keeps its translation and has no rotation")
{
    namespace math = core::math;
    const math::trs read =
        math::to_trs(math::translate(math::vec3{4.0f, 5.0f, 6.0f}) * math::scale(math::vec3{1.0f, 0.0f, 1.0f}));
    CHECK(read.translation.x == doctest::Approx(4.0f));
    CHECK(read.translation.z == doctest::Approx(6.0f));
    CHECK(read.scale.y == doctest::Approx(0.0f));
    CHECK(read.rotation.w == doctest::Approx(1.0f));
}
