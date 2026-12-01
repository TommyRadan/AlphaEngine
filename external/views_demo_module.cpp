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

// Several cameras in one frame: a security camera renders the scene into a
// render texture that a monitor in the scene shows, and the view switches
// between one camera on the whole window and a split screen, two cameras
// side by side, every few seconds (Tab switches at once). The renderer
// renders the security camera's view first, since the monitor samples its
// texture, then the window's views.

namespace
{
    namespace math = core::math;

    // How long each mode of the window lasts before the demo switches.
    constexpr float mode_seconds = 2.5f;

    // The size of the security camera's render texture: small, since a view
    // holds its own full set of intermediate targets.
    constexpr uint32_t monitor_resolution = 256;

    // The left and right halves of the window.
    constexpr rendering_engine::camera_viewport left_half{0.0f, 0.0f, 0.5f, 1.0f};
    constexpr rendering_engine::camera_viewport right_half{0.5f, 0.0f, 0.5f, 1.0f};

    // Turns its node about the world up axis at @p rate radians a second,
    // around the node's parent.
    struct spin final : runtime::behavior
    {
        explicit spin(float rate) : m_rate{rate} {}

        void on_update(double delta_time) override
        {
            m_angle += m_rate * static_cast<float>(delta_time);
            owner().transform.set_rotation(math::vec3{0.0f, 0.0f, m_angle});
        }

    private:
        float m_rate{0.0f};
        float m_angle{0.0f};
    };

    // Swings its camera node to and fro about the world up axis, looking at
    // the middle of the scene from where it stands.
    struct pan final : runtime::behavior
    {
        explicit pan(math::vec3 target) : m_target{target} {}

        void on_update(double delta_time) override
        {
            m_time += static_cast<float>(delta_time);
            const float swing = 1.5f * std::sin(0.6f * m_time);
            owner().look_at(m_target + math::vec3{0.0f, swing, 0.0f});
        }

    private:
        math::vec3 m_target{};
        float m_time{0.0f};
    };

    // Holds what the demo owns that its nodes only point at — the materials
    // and the render texture the monitor shows — and switches the window
    // between one camera and a split screen: the first camera covers the
    // whole window or its left half, the second, enabled only in split
    // screen, the right half.
    struct views_demo final : runtime::behavior
    {
        views_demo(std::vector<std::unique_ptr<rendering_engine::standard_material>> materials,
                   std::shared_ptr<rendering_engine::render_texture> monitor_texture,
                   rendering_engine::camera& first,
                   rendering_engine::camera& second)
            : m_materials{std::move(materials)}, m_monitor_texture{std::move(monitor_texture)}, m_first{&first},
              m_second{&second}
        {
        }

        void on_enable() override
        {
            apply();
        }

        void on_update(double delta_time) override
        {
            m_time += static_cast<float>(delta_time);
            const bool switch_now = services().input->was_action_pressed("views_demo_switch");
            if (m_time >= mode_seconds || switch_now)
            {
                m_time = 0.0f;
                m_split = !m_split;
                apply();
            }
        }

    private:
        void apply()
        {
            m_first->set_viewport(m_split ? left_half : rendering_engine::camera_viewport{});
            m_second->set_viewport(right_half);
            m_second->set_enabled(m_split);
        }

        std::vector<std::unique_ptr<rendering_engine::standard_material>> m_materials;
        std::shared_ptr<rendering_engine::render_texture> m_monitor_texture;
        rendering_engine::camera* m_first;
        rendering_engine::camera* m_second;
        float m_time{0.0f};
        bool m_split{false};
    };

    // A child of @p parent carrying the light @p light.
    runtime::node&
    spawn_light(runtime::scene& scene, runtime::node& parent, std::unique_ptr<rendering_engine::light> light)
    {
        runtime::node& holder = scene.create_node({}, &parent);
        holder.add_component(runtime::light_component{std::move(light)});
        return holder;
    }

    // A child of @p parent at @p position looking at @p target, carrying a
    // perspective camera, which @p camera is pointed at.
    runtime::node& spawn_camera(runtime::scene& scene,
                                runtime::node& parent,
                                const char* name,
                                const math::vec3& position,
                                const math::vec3& target,
                                rendering_engine::camera*& camera)
    {
        runtime::node& holder = scene.create_node(name, &parent);
        holder.transform.set_position(position);
        holder.look_at(target);
        // A 60-degree vertical field of view (in radians).
        auto lens = std::make_unique<rendering_engine::perspective_camera>(1.05f, 16.0f / 9.0f, 0.1f, 200.0f);
        camera = lens.get();
        holder.add_component(runtime::camera_component{std::move(lens)});
        return holder;
    }
} // namespace

GAME_MODULE(views_demo)
{
    auto& renderer = *services.renderer;
    auto& cache = *services.assets;
    services.input->bind_action("views_demo_switch", {core::action_binding::from_key(core::key_code::tab)});

    runtime::node& demo = scene.create_node("views_demo");

    // The scene: a ground plane and a ring of shapes turning about the
    // origin, each in a colour of its own.
    auto& ground_material = renderer.get_phong_material();
    ground_material.set_diffuse(assets::color{150, 150, 160, 255});
    auto plane = cache.get_or_create_mesh(assets::mesh_generators::plane{.width = 40.0f, .height = 40.0f});
    runtime::node& ground = scene.create_node("ground", &demo);
    ground.transform.set_position(math::vec3{0.0f, 0.0f, -1.0f});
    ground.add_component(runtime::mesh_component{&ground_material, std::move(plane)});

    runtime::node& ring = scene.create_node("ring", &demo);
    runtime::add_behavior<spin>(ring, 0.4f);
    const assets::color colors[] = {{230, 80, 70, 255}, {90, 200, 110, 255}, {80, 130, 230, 255}, {230, 200, 70, 255}};
    auto sphere = cache.get_or_create_mesh(assets::mesh_generators::sphere{});
    auto box = cache.get_or_create_mesh(assets::mesh_generators::box{});
    std::vector<std::unique_ptr<rendering_engine::standard_material>> materials;
    for (int i = 0; i < 4; ++i)
    {
        auto material = renderer.create_standard_material();
        material->set_base_color(colors[i]);
        material->set_roughness(0.4f);
        runtime::node& shape = scene.create_node({}, &ring);
        const float angle = math::half_pi * static_cast<float>(i);
        shape.transform.set_position(math::vec3{2.5f * std::cos(angle), 2.5f * std::sin(angle), 0.0f});
        shape.add_component(runtime::mesh_component{material.get(), (i % 2 == 0) ? sphere : box});
        materials.push_back(std::move(material));
    }

    auto ambient = std::make_unique<rendering_engine::ambient_light>();
    ambient->color = math::vec3{1.0f, 1.0f, 1.0f};
    ambient->intensity = 0.2f;
    spawn_light(scene, demo, std::move(ambient));
    auto sun_light = std::make_unique<rendering_engine::directional_light>();
    sun_light->color = math::vec3{1.0f, 1.0f, 1.0f};
    sun_light->intensity = 1.2f;
    sun_light->cast_shadow = true;
    runtime::node& sun = spawn_light(scene, demo, std::move(sun_light));
    sun.look_at(sun.world_position() + math::vec3{1.0f, -0.4f, -0.7f});

    // The security camera renders into a render texture. It stands to the
    // side of the ring and looks across it, away from the monitor, so the
    // monitor that samples its texture is never in its own view.
    auto monitor_texture =
        std::make_shared<rendering_engine::render_texture>(*services.gpu, monitor_resolution, monitor_resolution);
    rendering_engine::camera* security = nullptr;
    runtime::node& security_node =
        spawn_camera(scene, demo, "security_camera", math::vec3{0.0f, -7.0f, 3.0f}, math::vec3{}, security);
    security->set_target(monitor_texture);
    runtime::add_behavior<pan>(security_node, math::vec3{0.0f, 0.0f, 0.0f});

    // The monitor, behind the ring as the first camera sees it: a panel
    // facing -X, upright, whose emissive map is the security camera's image.
    auto monitor_material = renderer.create_standard_material();
    monitor_material->set_base_color(assets::color{0, 0, 0, 255});
    monitor_material->set_emissive(assets::color{255, 255, 255, 255});
    monitor_material->set_emissive_map(monitor_texture->asset());
    auto panel = cache.get_or_create_mesh(assets::mesh_generators::plane{.width = 3.2f, .height = 3.2f});
    runtime::node& monitor = scene.create_node("monitor", &demo);
    monitor.transform.set_position(math::vec3{5.0f, 0.0f, 1.0f});
    monitor.transform.set_quaternion(math::quat_from_basis(
        math::vec3{0.0f, -1.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{-1.0f, 0.0f, 0.0f}));
    monitor.add_component(runtime::mesh_component{monitor_material.get(), std::move(panel)});
    materials.push_back(std::move(monitor_material));

    // The window's cameras: the first from -X toward the monitor, the second
    // from above and to the side, used only in split screen.
    rendering_engine::camera* first = nullptr;
    spawn_camera(scene, demo, "first_camera", math::vec3{-8.0f, 0.0f, 2.5f}, math::vec3{2.0f, 0.0f, 0.5f}, first);
    rendering_engine::camera* second = nullptr;
    spawn_camera(scene, demo, "second_camera", math::vec3{-2.0f, 8.0f, 7.0f}, math::vec3{1.0f, 0.0f, 0.0f}, second);

    runtime::add_behavior<views_demo>(demo, std::move(materials), std::move(monitor_texture), *first, *second);
}
