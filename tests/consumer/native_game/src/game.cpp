// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file game.cpp
 * @brief The native consumer game (see ../CMakeLists.txt): a game module, @c consumer_native, which builds a
 *        lit, turning sphere in front of the startup scene's camera, and the game's entry point, which offers
 *        it to the application.
 */

#include <alpha/application.hpp>
#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>
#include <alpha/scene.hpp>

#include <memory>
#include <utility>

namespace
{
    /** @brief Turns its node about the world up axis at one radian a second. */
    struct turn final : runtime::behavior
    {
        void on_update(double delta_time) override
        {
            m_angle += static_cast<float>(delta_time);
            owner().transform.set_rotation(core::math::vec3{0.0f, 0.0f, m_angle});
        }

    private:
        float m_angle{0.0f};
    };
} // namespace

GAME_MODULE(consumer_native)
{
    std::shared_ptr<rendering_engine::phong_material> material =
        services.renderer->materials().create_material_as<rendering_engine::phong_material>("phong");
    material->set_diffuse(assets::color{230, 126, 34, 255});
    material->set_specular(assets::color{255, 255, 255, 255});
    material->set_shininess(48.0f);

    runtime::node& sphere = scene.create_node("sphere");
    sphere.add_component(
        runtime::mesh_component{material, services.assets->get_or_create_mesh(assets::mesh_generators::sphere{})});
    runtime::add_behavior<turn>(sphere);

    auto ambient = std::make_unique<rendering_engine::ambient_light>();
    ambient->intensity = 0.2f;
    scene.create_node("ambient").add_component(runtime::light_component{std::move(ambient)});

    auto sun_light = std::make_unique<rendering_engine::directional_light>();
    runtime::node& sun = scene.create_node("sun");
    sun.look_at(sun.world_position() + core::math::vec3{1.0f, -0.4f, -0.6f});
    sun.add_component(runtime::light_component{std::move(sun_light)});
}

void app::register_modules(application& application)
{
    register_consumer_native_module(application.modules());
}
