// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>

#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace
{
    namespace math = core::math;

    // Number of samples along the helix strip.
    constexpr int sample_count = 400;

    // Turns its node about the Y axis at a constant rate.
    struct turntable final : runtime::behavior
    {
        void on_update(double delta_time) override
        {
            m_angle += rotation_speed * static_cast<float>(delta_time);
            owner().transform.set_rotation(math::vec3{0.0f, m_angle, 0.0f});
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

GAME_MODULE(line_demo)
{
    std::shared_ptr<rendering_engine::line_material> material =
        services.renderer->materials().create_material_as<rendering_engine::line_material>("line");
    material->set_color(assets::color{255, 255, 255, 255});

    // Sample a vertical helix and colour each vertex along the way so the
    // strip reads as a continuous rainbow ribbon.
    std::vector<math::vec3> positions;
    std::vector<math::vec3> colors;
    positions.reserve(sample_count);
    colors.reserve(sample_count);

    const float turns = 4.0f;
    for (int i = 0; i < sample_count; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(sample_count - 1);
        const float angle = turns * 2.0f * math::pi * t;
        const math::vec3 position{std::cos(angle), 2.0f * t - 1.0f, std::sin(angle)};
        positions.push_back(position);
        colors.push_back(math::vec3{0.5f + 0.5f * std::cos(angle), t, 0.5f + 0.5f * std::sin(angle)});
    }

    auto strip = std::make_unique<rendering_engine::line_mesh>(*services.gpu, material.get());
    strip->set_mode(rendering_engine::line_mode::strip);
    strip->set_positions(positions, colors);

    // The helix turns with its node.
    runtime::node& helix = scene.create_node("helix");
    helix.add_component(runtime::renderable_component{std::move(strip)});
    helix.add_component(material_holder{material});
    runtime::add_behavior<turntable>(helix);
}
