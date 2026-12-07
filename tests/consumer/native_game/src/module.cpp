// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file module.cpp
 * @brief The native consumer game's game module (see ../CMakeLists.txt), @c consumer_native, which builds a lit,
 *        turning sphere in front of the startup scene's camera and, beside it, a cube drawn with a material type of
 *        the game's own whose shader is in the game's content (content/shaders/consumer/glow.hlsl). The game's
 *        executable offers it from game.cpp; the module is also built into the game module library
 *        ConsumerGameplay, which offers it from library.cpp (../../module_game/), and which a tools build on the
 *        shared engine reloads when it is rebuilt: the turning behaviour is registered by name with its angle, so a
 *        reload keeps it. The sphere runs a behaviour tree built in code, a repeat over a task of the game's own
 *        (@c consumer_count), registered as the module's code loads, so a reload registers the next build's. It
 *        includes the whole public API, which compiles against the API's include directory alone.
 */

#include <alpha/alpha.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <utility>

#ifndef CONSUMER_TURN_SPEED
/// How fast @c turn turns, in radians a second: a second build of the module library is compiled with another
/// speed, which CI's consumer job swaps in while the game runs to show a reload (../../module_game/).
#define CONSUMER_TURN_SPEED 1
#endif

namespace
{
    /** @brief Turns its node about the world up axis at @c CONSUMER_TURN_SPEED radians a second. */
    struct turn final : runtime::behavior
    {
        /** @brief How far it has turned, in radians: registered, so a reload of the module library keeps it. */
        float angle{0.0f};

        void on_enable() override
        {
            LOG_INF("consumer turn: speed %d, angle %.2f", CONSUMER_TURN_SPEED, static_cast<double>(angle));
#if CONSUMER_TURN_SPEED != 1
            // The second build lays its image out unlike the first, so code
            // the reload leaves behind in the first is not found at the same
            // addresses in the second by chance.
            static const std::array<char, std::size_t{1} << 20> layout_shift{1};
            const char* volatile shifted = layout_shift.data();
            (void)shifted;
#endif
        }

        void on_update(double delta_time) override
        {
            angle += static_cast<float>(delta_time) * static_cast<float>(CONSUMER_TURN_SPEED);
            owner().transform.set_rotation(core::math::vec3{0.0f, 0.0f, angle});
        }
    };

    /**
     * @brief The game's behaviour tree task @c consumer_count: adds its @c step argument to the blackboard's
     *        @c runs and succeeds, logging its first run.
     */
    struct count_task final : runtime::ai::task
    {
        runtime::ai::status start(runtime::ai::task_context& context) override
        {
            return update(context);
        }

        runtime::ai::status update(runtime::ai::task_context& context) override
        {
            const double step = context.arg_number("step", 1.0);
            const double runs = context.board.get_number("runs") + step;
            context.board.set("runs", runs);
            if (runs == step)
            {
                LOG_INF("consumer behaviour tree: the game's task ran");
            }
            return runtime::ai::status::success;
        }
    };

    /**
     * @brief A tree of two nodes: a repeat, for ever, over @c consumer_count; shared through the engine, so the
     *        module library's code does not release it.
     */
    std::shared_ptr<const alpha::behavior_tree> count_tree()
    {
        alpha::behavior_tree_node root;
        root.type = alpha::behavior_node_type::repeat;
        root.name = "root";
        root.children = {1};
        alpha::behavior_tree_node count;
        count.type = alpha::behavior_node_type::task;
        count.name = "count";
        count.leaf = "consumer_count";
        count.args["step"] = 1.0;
        alpha::behavior_tree tree;
        tree.nodes = {std::move(root), std::move(count)};
        return alpha::ai::share_tree(std::move(tree));
    }

    /** @brief The "consumer_glow" material type: one colour parameter, its shader in the game's content. */
    rendering_engine::material_template_descriptor glow_descriptor()
    {
        rendering_engine::material_template_descriptor descriptor{};
        descriptor.name = "consumer_glow";
        descriptor.vertex_shader.path = "consumer/glow.hlsl";
        descriptor.fragment_shader.path = descriptor.vertex_shader.path;
        descriptor.required_vertex_format = assets::vertex_format::position_uv_normal;
        descriptor.parameters = {
            {"color", rendering_engine::material_parameter_type::float4, {0.2f, 0.6f, 1.0f, 1.0f}},
        };
        return descriptor;
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_behavior<turn>("consumer_turn").field("angle", &turn::angle);
    // Registered as the module's code loads: the engine drops it as a module library holding it unloads.
    alpha::ai::register_task("consumer_count",
                             [](const alpha::behavior_tree_node&) { return std::make_unique<count_task>(); });
}

GAME_MODULE(consumer_native)
{
    std::shared_ptr<rendering_engine::phong_material> material =
        services.renderer->materials().create_shared_material_as<rendering_engine::phong_material>("phong");
    material->set_diffuse(assets::color{230, 126, 34, 255});
    material->set_specular(assets::color{255, 255, 255, 255});
    material->set_shininess(48.0f);

    runtime::node& sphere = scene.create_node("sphere");
    sphere.add_component(
        runtime::mesh_component{material, services.assets->get_or_create_mesh(assets::mesh_generators::sphere{})});
    runtime::add_behavior<turn>(sphere);
    sphere.add_component(alpha::behavior_tree_component{count_tree()});

    rendering_engine::material_library& materials = services.renderer->materials();
    if (materials.register_template(glow_descriptor()) != nullptr)
    {
        std::shared_ptr<rendering_engine::material> glow = materials.create_shared_material("consumer_glow");
        (void)glow->set_color("color", assets::color{60, 170, 255, 255});
        runtime::node& cube = scene.create_node("glow_cube");
        cube.transform.set_position(core::math::vec3{0.0f, 2.5f, 0.0f});
        cube.add_component(
            runtime::mesh_component{glow, services.assets->get_or_create_mesh(assets::mesh_generators::box{})});
        runtime::add_behavior<turn>(cube);
    }

    auto ambient = rendering_engine::ambient_light::create();
    ambient->intensity = 0.2f;
    scene.create_node("ambient").add_component(runtime::light_component{std::move(ambient)});

    auto sun_light = rendering_engine::directional_light::create();
    runtime::node& sun = scene.create_node("sun");
    sun.look_at(sun.world_position() + core::math::vec3{1.0f, -0.4f, -0.6f});
    sun.add_component(runtime::light_component{std::move(sun_light)});

    // A warm rectangle light above and in front of the sphere, facing it,
    // so the smoke runs draw a rect light through the phong material, the
    // standard material and the material graphs alike.
    auto panel_light = rendering_engine::rect_light::create();
    panel_light->color = core::math::vec3{1.0f, 0.85f, 0.6f};
    panel_light->intensity = 2.0f;
    panel_light->width = 1.5f;
    panel_light->height = 0.75f;
    panel_light->range = 8.0f;
    runtime::node& panel = scene.create_node("panel_light");
    panel.transform.set_position(core::math::vec3{-1.5f, 0.0f, 1.5f});
    panel.look_at(core::math::vec3{0.0f, 0.0f, 0.0f});
    panel.add_component(runtime::light_component{std::move(panel_light)});

    // A cool disc light below and to the side, casting a shadow, and a tube
    // light behind the sphere, so the smoke runs draw every area light
    // shape and an area light's shadow.
    auto lamp_light = rendering_engine::disc_light::create();
    lamp_light->color = core::math::vec3{0.6f, 0.75f, 1.0f};
    lamp_light->intensity = 2.0f;
    lamp_light->radius = 0.5f;
    lamp_light->range = 8.0f;
    lamp_light->cast_shadow = true;
    runtime::node& lamp = scene.create_node("lamp_light");
    lamp.transform.set_position(core::math::vec3{1.5f, -1.0f, 1.0f});
    lamp.look_at(core::math::vec3{0.0f, 0.0f, 0.0f});
    lamp.add_component(runtime::light_component{std::move(lamp_light)});

    auto neon_light = rendering_engine::tube_light::create();
    neon_light->color = core::math::vec3{1.0f, 0.4f, 0.8f};
    neon_light->intensity = 4.0f;
    neon_light->length = 2.0f;
    neon_light->radius = 0.05f;
    neon_light->range = 8.0f;
    runtime::node& neon = scene.create_node("neon_light");
    neon.transform.set_position(core::math::vec3{0.0f, 1.5f, 1.0f});
    neon.add_component(runtime::light_component{std::move(neon_light)});
}
