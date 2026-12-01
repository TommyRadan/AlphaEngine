// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

// Many shadowed local lights at once: a plaza of pillars and crates under
// six shadow-casting spot lights in a ring and six shadow-casting point
// lights drifting between the pillars, every one in tiles of its own in
// the shadow atlas (a spot light's one tile, a point light's six, one per
// cube face), under a faint ambient fill and no sun. The spot lights sweep
// their beams slowly around the plaza's centre and most point lights
// circle it, so the shadows turn with them; the point lights that stand
// still keep their tiles' depth from frame to frame. With the default settings the four
// most relevant lights of each kind cast, the first with the largest tiles
// and the rest with smaller ones, and the rest are lit unshadowed: the
// settings' shadowed-light counts and the atlas's room are what decide.
// The plaza lies ahead of the fly camera's start (+X), its ground below
// the eye.

namespace
{
    namespace math = core::math;

    constexpr int spot_light_count = 6;
    constexpr int point_light_count = 6;

    constexpr float ground_height = -1.5f;
    constexpr math::vec3 plaza_centre{10.0f, 0.0f, ground_height};
    constexpr float plaza_size = 36.0f;

    constexpr std::array<math::vec3, 6> palette{math::vec3{1.0f, 0.55f, 0.3f},
                                                math::vec3{0.45f, 0.7f, 1.0f},
                                                math::vec3{0.55f, 1.0f, 0.45f},
                                                math::vec3{1.0f, 0.4f, 0.75f},
                                                math::vec3{1.0f, 0.9f, 0.55f},
                                                math::vec3{0.7f, 0.5f, 1.0f}};

    // Moves the lights: a spot light stays where it hangs and aims at a
    // point circling the plaza's centre; a point light circles the centre
    // itself, at its own height.
    struct light_sweep final : runtime::behavior
    {
        struct mover
        {
            runtime::node* node{nullptr};
            float radius{0.0f};
            float speed{0.0f};
            float phase{0.0f};
            float height{0.0f};
            bool spot{false};
        };

        void add(const mover& light)
        {
            m_movers.push_back(light);
            move(light);
        }

        void on_update(double delta_time) override
        {
            m_time += static_cast<float>(delta_time);
            for (const mover& light : m_movers)
            {
                move(light);
            }
        }

    private:
        void move(const mover& light) const
        {
            const float angle = light.phase + light.speed * m_time;
            const math::vec3 around =
                plaza_centre + math::vec3{std::cos(angle) * light.radius, std::sin(angle) * light.radius, light.height};
            if (light.spot)
            {
                light.node->look_at(around);
            }
            else
            {
                light.node->transform.set_position(around);
            }
        }

        std::vector<mover> m_movers;
        float m_time{0.0f};
    };

    // Owns the demo's materials for as long as the meshes drawing with them.
    struct material_owner final : runtime::behavior
    {
        rendering_engine::standard_material* make(const assets::color& base, float roughness, float metalness)
        {
            auto material = services().renderer->create_standard_material();
            material->set_base_color(base);
            material->set_roughness(roughness);
            material->set_metalness(metalness);
            m_materials.push_back(std::move(material));
            return m_materials.back().get();
        }

    private:
        std::vector<std::unique_ptr<rendering_engine::standard_material>> m_materials;
    };
} // namespace

GAME_MODULE(shadow_atlas_demo)
{
    runtime::node& demo = scene.create_node("shadow_atlas_demo");
    auto* materials = runtime::add_behavior<material_owner>(demo);
    auto* sweep = runtime::add_behavior<light_sweep>(demo);
    if (materials == nullptr || sweep == nullptr)
    {
        return;
    }
    auto& cache = *services.assets;

    rendering_engine::standard_material* ground_material =
        materials->make(assets::color{170, 170, 175, 255}, 0.6f, 0.0f);
    rendering_engine::standard_material* pillar_material =
        materials->make(assets::color{205, 195, 180, 255}, 0.55f, 0.0f);
    rendering_engine::standard_material* crate_material = materials->make(assets::color{150, 110, 80, 255}, 0.7f, 0.0f);

    runtime::node& ground = scene.create_node("ground", &demo);
    ground.transform.set_position(plaza_centre);
    ground.add_component(runtime::mesh_component{
        ground_material,
        cache.get_or_create_mesh(assets::mesh_generators::plane{.width = plaza_size, .height = plaza_size})});

    // A ring of tall pillars round the centre and a crate between each
    // two, so every beam meets something that throws a shadow.
    auto pillar_mesh =
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 0.7f, .height = 0.7f, .depth = 3.5f});
    auto crate_mesh =
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 1.2f, .height = 1.2f, .depth = 1.2f});
    constexpr int pillar_count = 8;
    for (int i = 0; i < pillar_count; ++i)
    {
        const float angle = math::two_pi * static_cast<float>(i) / static_cast<float>(pillar_count);
        runtime::node& pillar = scene.create_node({}, &demo);
        pillar.transform.set_position(plaza_centre + math::vec3{std::cos(angle) * 4.5f, std::sin(angle) * 4.5f, 1.75f});
        pillar.add_component(runtime::mesh_component{pillar_material, pillar_mesh});

        const float between = angle + math::pi / static_cast<float>(pillar_count);
        runtime::node& crate = scene.create_node({}, &demo);
        crate.transform.set_position(plaza_centre +
                                     math::vec3{std::cos(between) * 7.0f, std::sin(between) * 7.0f, 0.6f});
        crate.transform.set_rotation(math::vec3{0.0f, 0.0f, between});
        crate.add_component(runtime::mesh_component{crate_material, crate_mesh});
    }

    auto ambient = std::make_unique<rendering_engine::ambient_light>();
    ambient->intensity = 0.05f;
    scene.create_node("ambient", &demo).add_component(runtime::light_component{std::move(ambient)});

    // The spot lights, hung in a ring above the plaza.
    for (int i = 0; i < spot_light_count; ++i)
    {
        auto light = std::make_unique<rendering_engine::spot_light>();
        light->color = palette[static_cast<std::size_t>(i)];
        light->intensity = 300.0f;
        light->range = 22.0f;
        light->outer_angle = 0.6f;
        light->inner_angle = 0.45f;
        light->cast_shadow = true;

        const float angle = math::two_pi * (static_cast<float>(i) + 0.5f) / static_cast<float>(spot_light_count);
        runtime::node& holder = scene.create_node({}, &demo);
        holder.transform.set_position(plaza_centre + math::vec3{std::cos(angle) * 9.0f, std::sin(angle) * 9.0f, 6.0f});
        holder.add_component(runtime::light_component{std::move(light)});

        light_sweep::mover beam{};
        beam.node = &holder;
        beam.radius = 2.0f;
        beam.speed = 0.25f;
        beam.phase = angle;
        beam.spot = true;
        sweep->add(beam);
    }

    // The point lights, low between the pillars and the crates, each
    // circling the centre at a radius and height of its own.
    for (int i = 0; i < point_light_count; ++i)
    {
        auto light = std::make_unique<rendering_engine::point_light>();
        light->color = palette[static_cast<std::size_t>(spot_light_count - 1 - i)];
        light->intensity = 25.0f;
        light->range = 12.0f;
        light->cast_shadow = true;

        runtime::node& holder = scene.create_node({}, &demo);
        holder.add_component(runtime::light_component{std::move(light)});

        light_sweep::mover orbit{};
        orbit.node = &holder;
        orbit.radius = i % 2 == 0 ? 5.8f : 9.0f;
        // Every third light stands still: with nothing moving under it, its
        // six tiles keep their depth from frame to frame.
        orbit.speed = i % 3 == 0 ? 0.0f : (i % 2 == 0 ? -0.2f : 0.15f);
        orbit.phase = math::two_pi * static_cast<float>(i) / static_cast<float>(point_light_count);
        orbit.height = 1.2f + 0.4f * static_cast<float>(i % 3);
        sweep->add(orbit);
    }
}
