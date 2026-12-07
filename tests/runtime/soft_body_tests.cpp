// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/vertex.hpp>
#include <core/math/math.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/physics/soft_body.hpp>
#include <tests/runtime/physics_fixture.hpp>

// The soft bodies are registered through the world's attach calls with the heap state a soft body component would
// own, so the world runs without the engine, a mesh component or a GPU.

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    // The particles of a plane of @p columns x @p rows quads in its XY plane, welded as a soft body component welds
    // the plane it draws.
    physics::soft_body_mesh plane(float width, float height, unsigned int columns, unsigned int rows)
    {
        const assets::mesh_data data = assets::mesh_generators::generate(assets::mesh_generators::plane{
            .width = width, .height = height, .width_segments = columns, .height_segments = rows});
        const std::size_t count = data.vertex_bytes.size() / data.vertex_stride;
        std::vector<math::vec3> positions(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            assets::vertex_position_uv_normal v{};
            std::memcpy(&v, data.vertex_bytes.data() + i * data.vertex_stride, sizeof(v));
            positions[i] = v.pos;
        }
        return physics::weld(positions, data.indices).mesh;
    }

    // A unit-radius ball of a few hundred particles, its seams welded.
    physics::soft_body_mesh ball()
    {
        const assets::mesh_data data =
            assets::mesh_generators::generate(assets::mesh_generators::sphere{.stacks = 12, .slices = 24});
        const std::size_t count = data.vertex_bytes.size() / data.vertex_stride;
        std::vector<math::vec3> positions(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            assets::vertex_position_uv_normal v{};
            std::memcpy(&v, data.vertex_bytes.data() + i * data.vertex_stride, sizeof(v));
            positions[i] = v.pos;
        }
        return physics::weld(positions, data.indices, 1.0e-3f).mesh;
    }

    // How far @p p is from the flag's pole, the segment its pinned edge lies on: x = -1, y = 0, z from 2.375 to
    // 3.625.
    float from_pole(const math::vec3& p)
    {
        const float z = std::clamp(p.z, 2.375f, 3.625f);
        return math::distance(p, math::vec3{-1.0f, 0.0f, z});
    }

    bool finite(const math::vec3& v)
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    // The largest distance a particle moved over the last step.
    float fastest(const physics::soft_body_state& state)
    {
        float most = 0.0f;
        for (std::size_t i = 0; i < state.current.size() && i < state.previous.size(); ++i)
        {
            most = std::max(most, math::distance(state.current[i], state.previous[i]));
        }
        return most;
    }

    // A flag of 2 x 1.25 metres, 32 x 20 quads, hung from a pole along its -X edge: the plane stood up by turning
    // its node a quarter turn about X, so the mesh's +Y is the world's +Z.
    struct flag
    {
        tests::physics_fixture& fixture;
        runtime::node& pole;
        physics::soft_body_state state;

        explicit flag(tests::physics_fixture& f) : fixture{f}, pole{f.scene.create_node()}
        {
            pole.transform.set_position(math::vec3{0.0f, 0.0f, 3.0f});
            pole.transform.set_quaternion(math::quat_from_euler(math::vec3{math::half_pi, 0.0f, 0.0f}));
            auto mesh = std::make_shared<physics::soft_body_mesh>(plane(2.0f, 1.25f, 32, 20));
            physics::pin_side(*mesh, physics::soft_body_pin::min_x);
            state.mesh = std::move(mesh);
            state.settings.mass = 0.4f;
            state.settings.stretch_compliance = 1.0e-5f;
            state.settings.shear_compliance = 1.0e-5f;
            state.settings.bend_compliance = 1.0e-3f;
        }

        ~flag()
        {
            fixture.world.detach(state);
        }

        flag(const flag&) = delete;
        flag& operator=(const flag&) = delete;
        flag(flag&&) = delete;
        flag& operator=(flag&&) = delete;
    };
} // namespace

TEST_CASE("weld: merges the vertices a mesh splits along its seams and keeps its triangles")
{
    // Two quads side by side, each with vertices of its own: six of eight vertices are shared.
    const std::vector<math::vec3> positions{
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {2.0f, 0.0f, 0.0f},
        {2.0f, 1.0f, 0.0f},
        {1.0f, 1.0f, 0.00001f},
    };
    const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 1, 4, 2};
    const physics::welded_mesh welded = physics::weld(positions, indices);
    CHECK(welded.mesh.positions.size() == 6);
    // The last triangle collapses, its first two corners welded into one.
    CHECK(welded.mesh.triangles.size() == 12);
    CHECK(welded.particle_of[4] == welded.particle_of[1]);
    CHECK(welded.particle_of[7] == welded.particle_of[2]);
    CHECK(welded.particle_of[5] != welded.particle_of[6]);
}

TEST_CASE("weld: drops triangles that name a vertex out of range")
{
    const std::vector<math::vec3> positions{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
    const physics::welded_mesh welded = physics::weld(positions, std::vector<std::uint32_t>{0, 1, 2, 0, 1, 7});
    CHECK(welded.mesh.triangles.size() == 3);
}

TEST_CASE("pin_side: pins the particles on the side it names")
{
    physics::soft_body_mesh mesh = plane(2.0f, 1.0f, 4, 2);
    REQUIRE(mesh.positions.size() == 15);
    physics::pin_side(mesh, physics::soft_body_pin::max_y);
    REQUIRE(mesh.pinned.size() == mesh.positions.size());
    std::size_t pinned = 0;
    for (std::size_t i = 0; i < mesh.positions.size(); ++i)
    {
        CHECK((mesh.pinned[i] != 0) == (mesh.positions[i].y > 0.49f));
        pinned += mesh.pinned[i] != 0 ? 1 : 0;
    }
    CHECK(pinned == 5);
    physics::pin_side(mesh, physics::soft_body_pin::none);
    CHECK(std::count(mesh.pinned.begin(), mesh.pinned.end(), std::uint8_t{1}) == 5);
}

TEST_CASE("soft body: a curtain hangs from its rail and settles")
{
    tests::physics_fixture fixture;
    flag cloth{fixture};
    // Pinned along its top edge instead of the pole's.
    auto mesh = std::make_shared<physics::soft_body_mesh>(*cloth.state.mesh);
    mesh->pinned.clear();
    physics::pin_side(*mesh, physics::soft_body_pin::max_y);
    cloth.state.mesh = mesh;
    cloth.state.settings.linear_damping = 1.0f;
    fixture.world.attach(cloth.pole, cloth.state);
    fixture.world.step(tests::physics_fixture::step_seconds);
    CHECK(fixture.world.soft_body_count() == 1);
    REQUIRE(cloth.state.simulated);
    REQUIRE(cloth.state.current.size() == mesh->positions.size());
    const std::vector<math::vec3> rest = cloth.state.current;

    for (int i = 0; i < 64 * 10; ++i)
    {
        fixture.world.step(tests::physics_fixture::step_seconds);
    }
    for (std::size_t i = 0; i < mesh->positions.size(); ++i)
    {
        REQUIRE(finite(cloth.state.current[i]));
        if (mesh->pinned[i] != 0)
        {
            // Pinned particles stay on the rail.
            CHECK(math::distance(cloth.state.current[i], rest[i]) < 1.0e-3f);
        }
        else
        {
            // Hanging straight down where it was, stretched by its weight no more than a little.
            CHECK(std::abs(cloth.state.current[i].x - rest[i].x) < 0.01f);
            CHECK(std::abs(cloth.state.current[i].y) < 0.01f);
            CHECK(cloth.state.current[i].z == doctest::Approx(rest[i].z).epsilon(0.01));
        }
    }
    // At rest after ten seconds, then asleep.
    CHECK(fastest(cloth.state) < 1.0e-3f);
    for (int i = 0; i < 64 * 8 && !cloth.state.sleeping; ++i)
    {
        fixture.world.step(tests::physics_fixture::step_seconds);
    }
    CHECK(cloth.state.sleeping);
}

TEST_CASE("soft body: a flag in the wind flies steadily and states its cost")
{
    tests::physics_fixture fixture;
    flag cloth{fixture};
    cloth.state.settings.wind = math::vec3{8.0f, 3.0f, 0.0f};
    cloth.state.settings.wind_turbulence = 0.5f;
    fixture.world.attach(cloth.pole, cloth.state);
    fixture.world.step(tests::physics_fixture::step_seconds);
    REQUIRE(cloth.state.simulated);

    constexpr int k_steps = 64 * 10;
    double stepping = 0.0;
    for (int i = 0; i < k_steps; ++i)
    {
        const auto start = std::chrono::steady_clock::now();
        fixture.world.step(tests::physics_fixture::step_seconds);
        stepping += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        for (const math::vec3& p : cloth.state.current)
        {
            REQUIRE(finite(p));
            // Never further from the pole than the flag is wide.
            REQUIRE(from_pole(p) < 2.0f * 1.02f);
        }
    }
    float reach = 0.0f;
    for (const math::vec3& p : cloth.state.current)
    {
        reach += from_pole(p);
    }
    // The wind along +X holds the flag out from the pole, its particles on average further from it than half its
    // width, where a flag without wind crumples against its pole.
    CHECK(reach / static_cast<float>(cloth.state.current.size()) > 0.6f);
    // It flutters: the wind never lets it sleep.
    CHECK_FALSE(cloth.state.sleeping);
    MESSAGE("A 32 x 20 flag (" << cloth.state.current.size() << " particles) in the wind takes " << stepping / k_steps
                               << " ms a step at 5 iterations (unit-test build)");
}

TEST_CASE("soft body: a pinned edge follows its node")
{
    tests::physics_fixture fixture;
    flag cloth{fixture};
    fixture.world.attach(cloth.pole, cloth.state);
    fixture.world.step(tests::physics_fixture::step_seconds);
    // Moved a metre along +Y over a second, the pole drags the flag with it.
    for (int i = 1; i <= 64; ++i)
    {
        cloth.pole.transform.set_position(math::vec3{0.0f, static_cast<float>(i) / 64.0f, 3.0f});
        fixture.world.step(tests::physics_fixture::step_seconds);
    }
    const physics::soft_body_mesh& mesh = *cloth.state.mesh;
    for (std::size_t i = 0; i < mesh.positions.size(); ++i)
    {
        if (mesh.pinned[i] != 0)
        {
            CHECK(cloth.state.current[i].y == doctest::Approx(1.0f).epsilon(1.0e-3));
        }
    }
    float mean_y = 0.0f;
    for (const math::vec3& p : cloth.state.current)
    {
        mean_y += p.y;
    }
    mean_y /= static_cast<float>(cloth.state.current.size());
    CHECK(mean_y > 0.5f);
}

TEST_CASE("soft body: a pressurised ball keeps its volume on the floor")
{
    tests::physics_fixture fixture;
    fixture.add_floor();
    runtime::node& owner = fixture.scene.create_node();
    owner.transform.set_position(math::vec3{0.0f, 0.0f, 2.0f});
    physics::soft_body_state state;
    state.mesh = std::make_shared<physics::soft_body_mesh>(ball());
    state.settings.mass = 2.0f;
    state.settings.pressure = 2000.0f;
    state.settings.bend = physics::soft_body_bend::none;
    state.settings.double_sided = false;
    fixture.world.attach(owner, state);
    for (int i = 0; i < 64 * 4; ++i)
    {
        fixture.world.step(tests::physics_fixture::step_seconds);
    }
    REQUIRE(state.simulated);
    float low = 100.0f;
    float high = -100.0f;
    for (const math::vec3& p : state.current)
    {
        REQUIRE(finite(p));
        low = std::min(low, p.z);
        high = std::max(high, p.z);
    }
    // It lies on the floor, not through it, and stands most of its diameter tall.
    CHECK(low > -0.05f);
    CHECK(low < 0.1f);
    CHECK(high - low > 1.5f);
    fixture.world.detach(state);
    CHECK(fixture.world.soft_body_count() == 0);
}

TEST_CASE("soft body: the queries see it as its node, and a disabled node takes it out")
{
    tests::physics_fixture fixture;
    flag cloth{fixture};
    fixture.world.attach(cloth.pole, cloth.state);
    fixture.world.step(tests::physics_fixture::step_seconds);
    fixture.world.step(tests::physics_fixture::step_seconds);

    // The flag lies in the world's XZ plane, from x = -1 to 1 and z = 2.375 to 3.625.
    const std::optional<physics::raycast_hit> hit =
        fixture.world.raycast(math::ray{math::vec3{-0.9f, -5.0f, 3.0f}, math::vec3{0.0f, 1.0f, 0.0f}}, 10.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node == &cloth.pole);
    CHECK(hit->distance == doctest::Approx(5.0f).epsilon(0.02));

    cloth.state.active = false;
    fixture.world.refresh_active(cloth.state);
    CHECK(fixture.world.soft_body_count() == 0);
    CHECK_FALSE(cloth.state.simulated);
    fixture.world.step(tests::physics_fixture::step_seconds);
    CHECK_FALSE(fixture.world.raycast(math::ray{math::vec3{-0.9f, -5.0f, 3.0f}, math::vec3{0.0f, 1.0f, 0.0f}}, 10.0f));

    cloth.state.active = true;
    fixture.world.refresh_active(cloth.state);
    fixture.world.step(tests::physics_fixture::step_seconds);
    CHECK(fixture.world.soft_body_count() == 1);
    CHECK(cloth.state.simulated);
}

TEST_CASE("soft body: a change to its constraints builds it again at rest")
{
    tests::physics_fixture fixture;
    flag cloth{fixture};
    fixture.world.attach(cloth.pole, cloth.state);
    for (int i = 0; i < 64; ++i)
    {
        fixture.world.step(tests::physics_fixture::step_seconds);
    }
    const physics::soft_body_mesh& mesh = *cloth.state.mesh;
    // The far corner has fallen.
    const std::size_t far = mesh.positions.size() - 1;
    CHECK(cloth.state.current[far].z < 3.6f);
    cloth.state.settings.mass = 1.0f;
    fixture.world.step(tests::physics_fixture::step_seconds);
    // Built again at rest, then one step of fall.
    CHECK(cloth.state.current[far].z == doctest::Approx(3.625f).epsilon(0.01));
    CHECK(fixture.world.soft_body_count() == 1);
}
