// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <alpha/assets.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>
#include <alpha/scene.hpp>

// A Blinn-Phong lit sphere turning above a ground plane, under an ambient
// fill, a shadow-casting sun and a cool point light. The scene is a file,
// content/scenes/phong.scene.json, which the project loads as its startup
// scene: one "phong_demo" node holding the sphere (with the turntable
// behaviour this module registers), the ground and the three lights, each
// mesh drawn with the renderer's built-in Phong material. The module itself
// registers that behaviour and gives the built-in material its colours,
// which a scene file names only by template.

namespace
{
    // Turns its node about the world up axis (+Z) at a constant rate.
    struct turntable final : runtime::behavior
    {
        void on_update(double delta_time) override
        {
            m_angle += rotation_speed * static_cast<float>(delta_time);
            owner().transform.set_rotation(core::math::vec3{0.0f, 0.0f, m_angle});
        }

    private:
        static constexpr float rotation_speed = 3.14f / 4; // radians / second

        float m_angle{0.0f};
    };
} // namespace

REFLECT_TYPES()
{
    registry.register_behavior<turntable>("turntable");
}

GAME_MODULE(phong_demo)
{
    auto& material = services.renderer->get_phong_material();
    material.set_diffuse(assets::color{230, 126, 34, 255});
    material.set_specular(assets::color{255, 255, 255, 255});
    material.set_shininess(48.0f);
}
