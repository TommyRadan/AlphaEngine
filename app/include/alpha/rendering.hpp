// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file rendering.hpp
 * @brief What a game draws with: the renderer and its render world, materials (the built-in types, and the templates
 * and instances of the material library, game-defined types included), lights and environment probes, cameras, render
 * textures, fog, line strips, point clouds and instanced meshes, and the GPU device they are created on.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <rendering_engine/camera/camera_settings.hpp>
#include <rendering_engine/camera/orthographic_camera.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/fog.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/lighting/ambient_light.hpp>
#include <rendering_engine/lighting/directional_light.hpp>
#include <rendering_engine/lighting/disc_light.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/lighting/rect_light.hpp>
#include <rendering_engine/lighting/spot_light.hpp>
#include <rendering_engine/lighting/tube_light.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/basic_material.hpp>
#include <rendering_engine/materials/instanced_material.hpp>
#include <rendering_engine/materials/line_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_parameters.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/phong_material.hpp>
#include <rendering_engine/materials/point_cloud_material.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/render_texture.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/instanced_mesh.hpp>
#include <rendering_engine/renderables/line_mesh.hpp>
#include <rendering_engine/renderables/point_cloud.hpp>
#include <rendering_engine/renderer.hpp>

namespace alpha
{
    using rendering_engine::ambient_light;
    using rendering_engine::basic_material;
    using rendering_engine::camera;
    using rendering_engine::camera_settings;
    using rendering_engine::directional_light;
    using rendering_engine::disc_light;
    using rendering_engine::environment_probe;
    using rendering_engine::fog_mode;
    using rendering_engine::fog_settings;
    using rendering_engine::instanced_material;
    using rendering_engine::instanced_mesh;
    using rendering_engine::light;
    using rendering_engine::line_material;
    using rendering_engine::line_mesh;
    using rendering_engine::line_mode;
    using rendering_engine::material;
    using rendering_engine::material_library;
    using rendering_engine::material_parameter;
    using rendering_engine::material_parameter_type;
    using rendering_engine::material_params;
    using rendering_engine::material_template;
    using rendering_engine::material_template_descriptor;
    using rendering_engine::mesh_source;
    using rendering_engine::orthographic_camera;
    using rendering_engine::perspective_camera;
    using rendering_engine::phong_material;
    using rendering_engine::point_cloud;
    using rendering_engine::point_cloud_material;
    using rendering_engine::point_light;
    using rendering_engine::rect_light;
    using rendering_engine::render_texture;
    using rendering_engine::render_world;
    using rendering_engine::renderer;
    using rendering_engine::spot_light;
    using rendering_engine::standard_material;
    using rendering_engine::tube_light;
    /// The GPU device and the objects created on it (experimental, as alpha/render_passes.hpp).
    namespace gpu = rendering_engine::gpu;
} // namespace alpha
