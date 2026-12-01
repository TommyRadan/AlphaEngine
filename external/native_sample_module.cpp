// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file native_sample_module.cpp
 * @brief The native sample's gameplay: what a game writes in C++ against the
 *        public API (<alpha/...>), beside the scene files and Lua scripts
 *        the other projects run on.
 *
 * Crates rain onto a pad and pile up; a spinning beacon hangs above them, and
 * a probe sweeps a circle over the pile, a marker showing what it sees first
 * straight below. It shows the four ways native gameplay plugs in:
 *
 * - a **behaviour**, @c crate_rain: game logic on a node with lifecycle
 *   hooks, which spawns a crate with a dynamic rigidbody every so often and
 *   keeps the newest few;
 * - a **component**, @c spin: plain data on a node, with no logic of its own;
 * - a **system**, @c native_sample_probe: a function of the frame on the
 *   scheduler's update stage, which turns every @c spin node by its rate and
 *   moves the probe, and which the behaviour @c probe_owner registers and
 *   keeps;
 * - a **physics query**: the probe's raycast down through the physics world,
 *   which places the marker on the first body it hits.
 *
 * The project's startup scene (content/scenes/native_sample.scene.json)
 * holds the fly camera and quitting on Escape, as Lua scripts; this module
 * builds the rest when the project installs it.
 */

#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/physics.hpp>
#include <alpha/rendering.hpp>
#include <alpha/scene.hpp>

#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace
{
    namespace math = core::math;

    // Where the pile stands: the centre of the pad, on the ground.
    constexpr math::vec3 pad_centre{6.0f, 0.0f, -1.5f};

    // A standard material instance of the sample's own, shared by everything that draws with it.
    std::shared_ptr<rendering_engine::material>
    make_material(rendering_engine::renderer& renderer, const assets::color& base, float roughness)
    {
        std::shared_ptr<rendering_engine::standard_material> material =
            renderer.materials().create_material_as<rendering_engine::standard_material>("standard");
        material->set_base_color(base);
        material->set_roughness(roughness);
        return material;
    }

    /** @brief Turns its node about the world up axis at @ref rate radians a second; the probe system does it. */
    struct spin
    {
        float rate{1.0f};
        float angle{0.0f};
    };

    /**
     * @brief Spawns a crate above the pad every @ref m_period seconds of game
     *        time, at a point of a spiral, and keeps the newest
     *        @ref m_max_crates, destroying the oldest.
     */
    struct crate_rain final : runtime::behavior
    {
        crate_rain(std::shared_ptr<rendering_engine::mesh_asset> mesh,
                   std::shared_ptr<rendering_engine::material> paint)
            : m_mesh{std::move(mesh)}, m_paint{std::move(paint)}
        {
        }

        void on_fixed_update(double delta_time) override
        {
            m_until_next -= delta_time;
            if (m_until_next > 0.0)
            {
                return;
            }
            m_until_next = m_period;
            runtime::scene* scene = owner().scene();
            if (scene == nullptr)
            {
                return;
            }
            // Creating a node and its components from a hook is not deferred: the crate falls from the next step.
            const float angle = 2.4f * static_cast<float>(m_spawned);
            const float radius = 0.4f + 0.3f * static_cast<float>(m_spawned % 5);
            runtime::node& crate = scene->create_node(core::string_id{"crate"}, &owner());
            crate.transform.set_position(pad_centre +
                                         math::vec3{radius * std::cos(angle), radius * std::sin(angle), 5.0f});
            crate.transform.set_rotation(math::vec3{angle, 0.5f * angle, 0.0f});
            crate.add_component(runtime::mesh_component{m_paint, m_mesh});
            crate.add_component(runtime::rigidbody_component{runtime::physics::body_type::dynamic_body, 1.0f});
            m_crates.push_back(crate.handle());
            ++m_spawned;

            if (m_crates.size() > m_max_crates)
            {
                // Destroying a node from a hook goes through the scene's deferred commands.
                if (runtime::node* oldest = m_crates.front().get())
                {
                    scene->destroy_node(*oldest);
                }
                m_crates.erase(m_crates.begin());
            }
        }

    private:
        std::shared_ptr<rendering_engine::mesh_asset> m_mesh;
        std::shared_ptr<rendering_engine::material> m_paint;
        std::vector<runtime::node_handle> m_crates;
        std::size_t m_max_crates{16};
        std::size_t m_spawned{0};
        double m_period{0.5};
        double m_until_next{0.0};
    };

    /**
     * @brief Registers the sample's system while its node is enabled: each
     *        frame it turns every node with a @ref spin by its rate and
     *        sweeps the probe, whose raycast down places the marker on what
     *        it sees first.
     */
    struct probe_owner final : runtime::behavior
    {
        explicit probe_owner(runtime::node& marker) : m_marker{marker.handle()} {}

        void on_enable() override
        {
            m_probe = services().systems->add(
                runtime::stage::update, "native_sample_probe", [this](const runtime::frame_time& time) { step(time); });
        }

        void on_disable() override
        {
            m_probe = {};
        }

    private:
        void step(const runtime::frame_time& time)
        {
            runtime::scene* scene = owner().scene();
            if (scene == nullptr)
            {
                return;
            }
            const auto delta = static_cast<float>(time.delta);
            scene->each<spin>(
                [delta](runtime::node& turned, spin& rate)
                {
                    rate.angle += rate.rate * delta;
                    turned.transform.set_rotation(math::vec3{0.0f, 0.0f, rate.angle});
                });

            // The probe sweeps a circle above the pad; the physics world sees the bodies as of its last step.
            m_sweep += 0.8f * delta;
            const math::vec3 origin = pad_centre + math::vec3{2.0f * std::cos(m_sweep), 2.0f * std::sin(m_sweep), 8.0f};
            runtime::node* marker = m_marker.get();
            const runtime::physics::world* physics = services().physics;
            if (marker == nullptr || physics == nullptr)
            {
                return;
            }
            const std::optional<runtime::physics::raycast_hit> hit =
                physics->raycast(math::ray{origin, math::vec3{0.0f, 0.0f, -1.0f}}, 20.0f);
            marker->transform.set_position(hit.has_value() ? hit->point : origin);
        }

        runtime::node_handle m_marker;
        runtime::system_registration m_probe;
        float m_sweep{0.0f};
    };
} // namespace

GAME_MODULE(native_sample)
{
    rendering_engine::renderer& renderer = *services.renderer;
    rendering_engine::asset_cache& cache = *services.assets;
    runtime::node& sample = scene.create_node("native_sample");

    // The ground and the pad, static bodies: a collider alone, fitted to the box each draws.
    runtime::node& ground = scene.create_node("ground", &sample);
    ground.transform.set_position(pad_centre - math::vec3{0.0f, 0.0f, 0.1f});
    ground.add_component(runtime::mesh_component{
        make_material(renderer, assets::color{170, 172, 178, 255}, 0.9f),
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 24.0f, .height = 24.0f, .depth = 0.2f})});
    ground.add_component(runtime::collider_component{});

    runtime::node& pad = scene.create_node("pad", &sample);
    pad.transform.set_position(pad_centre + math::vec3{0.0f, 0.0f, 0.15f});
    pad.add_component(runtime::mesh_component{
        make_material(renderer, assets::color{90, 100, 120, 255}, 0.6f),
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 4.0f, .height = 4.0f, .depth = 0.3f})});
    pad.add_component(runtime::collider_component{});

    // The beacon: a component of data, turned by the sample's system.
    runtime::node& beacon = scene.create_node("beacon", &sample);
    beacon.transform.set_position(pad_centre + math::vec3{0.0f, 0.0f, 4.5f});
    beacon.add_component(runtime::mesh_component{
        make_material(renderer, assets::color{240, 200, 80, 255}, 0.3f),
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 1.6f, .height = 0.2f, .depth = 0.2f})});
    beacon.add_component(spin{.rate = 1.5f});

    // The marker the probe's raycast places.
    runtime::node& marker = scene.create_node("marker", &sample);
    marker.transform.set_scale(math::vec3{0.15f, 0.15f, 0.15f});
    marker.add_component(runtime::mesh_component{make_material(renderer, assets::color{230, 60, 50, 255}, 0.4f),
                                                 cache.get_or_create_mesh(assets::mesh_generators::sphere{})});

    auto ambient = std::make_unique<rendering_engine::ambient_light>();
    ambient->intensity = 0.2f;
    scene.create_node("ambient", &sample).add_component(runtime::light_component{std::move(ambient)});
    auto sun_light = std::make_unique<rendering_engine::directional_light>();
    sun_light->color = math::vec3{1.0f, 0.97f, 0.9f};
    sun_light->cast_shadow = true;
    runtime::node& sun = scene.create_node("sun", &sample);
    sun.look_at(sun.world_position() + math::vec3{1.0f, -0.4f, -0.6f});
    sun.add_component(runtime::light_component{std::move(sun_light)});

    runtime::add_behavior<crate_rain>(
        sample,
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 0.5f, .height = 0.5f, .depth = 0.5f}),
        make_material(renderer, assets::color{230, 126, 34, 255}, 0.6f));
    runtime::add_behavior<probe_owner>(sample, marker);
}
