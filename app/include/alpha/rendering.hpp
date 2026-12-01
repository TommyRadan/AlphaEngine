// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file rendering.hpp
 * @brief What a game draws with: the renderer and its render world, materials (the built-in types, and the templates
 * and instances of the material library, game-defined types included), lights and environment probes, cameras, render
 * textures, fog, line strips, point clouds and instanced meshes, and the GPU device they are created on.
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
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/lighting/spot_light.hpp>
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
