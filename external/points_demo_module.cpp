// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace
{
    namespace math = core::math;

    // Number of points on the Fibonacci-sphere cloud.
    constexpr int point_count = 2000;

    // Turns its node about the world up axis (+Z) at a constant rate.
    struct turntable final : runtime::behavior
    {
        void on_update(double delta_time) override
        {
            m_angle += rotation_speed * static_cast<float>(delta_time);
            owner().transform.set_rotation(math::vec3{0.0f, 0.0f, m_angle});
        }

    private:
        static constexpr float rotation_speed = 3.14f / 6; // radians / second

        float m_angle{0.0f};
    };

    // Keeps the demo's own material alive for as long as the node that
    // draws with it: the mesh source only points at it.
    struct material_holder
    {
        std::shared_ptr<rendering_engine::material> material;
    };
} // namespace

GAME_MODULE(points_demo)
{
    std::shared_ptr<rendering_engine::point_cloud_material> material =
        services.renderer->materials().create_material_as<rendering_engine::point_cloud_material>("points");
    material->set_size(6.0f);
    material->set_size_attenuation(true);
    material->set_color(assets::color{255, 255, 255, 255});

    // Scatter points evenly over a unit sphere with the Fibonacci
    // spiral, colouring each by its position so the cloud reads in 3D.
    std::vector<math::vec3> positions;
    std::vector<math::vec3> colors;
    positions.reserve(point_count);
    colors.reserve(point_count);

    const float golden_angle = math::pi * (3.0f - std::sqrt(5.0f));
    for (int i = 0; i < point_count; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(point_count - 1);
        const float z = 1.0f - 2.0f * t;
        const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
        const float theta = golden_angle * static_cast<float>(i);
        const math::vec3 position{radius * std::cos(theta), radius * std::sin(theta), z};
        positions.push_back(position);
        colors.push_back(math::vec3{0.5f + 0.5f * position.x, 0.5f + 0.5f * position.y, 0.5f + 0.5f * position.z});
    }

    auto dots = std::make_unique<rendering_engine::point_cloud>(*services.gpu, material.get());
    dots->set_positions(positions, colors);

    // The cloud turns with its node.
    runtime::node& cloud = scene.create_node("point_cloud");
    cloud.add_component(runtime::renderable_component{std::move(dots)});
    cloud.add_component(material_holder{material});
    runtime::add_behavior<turntable>(cloud);
}
