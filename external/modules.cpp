// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file modules.cpp
 * @brief The stock executable's game: every game module under external/,
 *        offered to the application by name.
 *
 * The project the executable runs (projects/) names the modules to install,
 * so choosing a game or a showcase needs no build change; a module that is
 * not registered here cannot be installed.
 */

#include <alpha/application.hpp>
#include <alpha/module.hpp>

// Defined by each module's GAME_MODULE(name) (alpha/module.hpp).
void register_camera_module(runtime::game_module_registry& registry);
void register_exit_module(runtime::game_module_registry& registry);
void register_custom_material_demo_module(runtime::game_module_registry& registry);
void register_fog_demo_module(runtime::game_module_registry& registry);
void register_gltf_demo_module(runtime::game_module_registry& registry);
void register_instanced_demo_module(runtime::game_module_registry& registry);
void register_line_demo_module(runtime::game_module_registry& registry);
void register_many_lights_demo_module(runtime::game_module_registry& registry);
void register_occlusion_demo_module(runtime::game_module_registry& registry);
void register_phong_demo_module(runtime::game_module_registry& registry);
void register_physics_demo_module(runtime::game_module_registry& registry);
void register_points_demo_module(runtime::game_module_registry& registry);
void register_post_tint_demo_module(runtime::game_module_registry& registry);
void register_scene_graph_demo_module(runtime::game_module_registry& registry);
void register_shadow_atlas_demo_module(runtime::game_module_registry& registry);
void register_shadow_demo_module(runtime::game_module_registry& registry);
void register_skybox_demo_module(runtime::game_module_registry& registry);
void register_ui_clip_demo_module(runtime::game_module_registry& registry);
void register_ui_demo_module(runtime::game_module_registry& registry);
void register_views_demo_module(runtime::game_module_registry& registry);

void app::register_modules(application& application)
{
    runtime::game_module_registry& registry = application.modules();
    register_camera_module(registry);
    register_exit_module(registry);
    register_custom_material_demo_module(registry);
    register_fog_demo_module(registry);
    register_gltf_demo_module(registry);
    register_instanced_demo_module(registry);
    register_line_demo_module(registry);
    register_many_lights_demo_module(registry);
    register_occlusion_demo_module(registry);
    register_phong_demo_module(registry);
    register_physics_demo_module(registry);
    register_points_demo_module(registry);
    register_post_tint_demo_module(registry);
    register_scene_graph_demo_module(registry);
    register_shadow_atlas_demo_module(registry);
    register_shadow_demo_module(registry);
    register_skybox_demo_module(registry);
    register_ui_clip_demo_module(registry);
    register_ui_demo_module(registry);
    register_views_demo_module(registry);
}
