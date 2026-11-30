// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gltf_demo_module.cpp
 * @brief Showcase for the glTF importer: loads the .gltf / .glb named by the
 *        ALPHAENGINE_GLTF environment variable, spawns it into a scene of its
 *        own and frames it with the camera.
 *
 * Set ALPHAENGINE_GLTF to a model path before launching. The model is loaded
 * in the background through the asset cache's load_gltf_async (parsed and
 * decoded on the worker pool; meshes and textures uploaded through the cache,
 * one standard_material per glTF material) and, once it is ready,
 * instantiated with runtime::instantiate_gltf_when_ready, which rotates the
 * +Y-up file into the engine's +Z-up world. A directional key light plus a
 * dim ambient fill light it; once it has spawned, a ground plane under its
 * bounds and a shadow-casting point and spot light either side of it, sized
 * to those bounds, show the shadows it casts in all three shadow passes (a
 * skinned model's too, posed as it animates). The @c gltf_showcase behaviour on the demo's
 * root node owns the model and, on the first frame after it spawned with a
 * camera rendering, puts that camera in front of the model's bounds looking
 * at its centre; WASD / mouse-look take over from there.
 */

#include "api/game_module.hpp"

#include <assets/color.hpp>
#include <assets/mesh_generators.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/lighting/ambient_light.hpp>
#include <rendering_engine/lighting/directional_light.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/lighting/spot_light.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scheduler.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <utility>
#include <vector>

namespace
{
    namespace math = core::math;

    // The root rotation instantiate_gltf applies (+90 degrees about X), so the
    // framing box is computed in the same space the nodes end up in.
    constexpr float k_half_sqrt2 = 0.70710678118f;
    constexpr math::quat k_gltf_to_engine{k_half_sqrt2, k_half_sqrt2, 0.0f, 0.0f};

    math::mat4 local_matrix(const assets::gltf_node& node)
    {
        return math::translate(node.translation) * math::to_mat4(node.rotation) * math::scale(node.scale);
    }

    // The node's matrix in the file's own (+Y up) space, composed up the
    // parent chain.
    math::mat4 file_space_matrix(const assets::gltf_document& document, std::size_t index)
    {
        math::mat4 result = local_matrix(document.nodes[index]);
        std::size_t parent = document.nodes[index].parent;
        while (parent != assets::gltf_npos)
        {
            result = local_matrix(document.nodes[parent]) * result;
            parent = document.nodes[parent].parent;
        }
        return result;
    }

    // World-space box around every imported primitive, for framing: each
    // primitive's bounds boxed through its node's file-space matrix and the
    // up-axis conversion, corner by corner. False when the model has no
    // primitive with bounds.
    bool compute_bounds(const rendering_engine::gltf_model& model, math::aabb& bounds)
    {
        const assets::gltf_document& document = model.document;
        bool has_bounds = false;
        for (std::size_t n = 0; n < document.nodes.size(); ++n)
        {
            if (document.nodes[n].primitives.empty())
            {
                continue;
            }
            const math::mat4 world = file_space_matrix(document, n);
            for (const std::size_t p : document.nodes[n].primitives)
            {
                if (p >= model.meshes.size() || model.meshes[p] == nullptr)
                {
                    continue;
                }
                const math::aabb& box = model.meshes[p]->bounds;
                for (int corner = 0; corner < 8; ++corner)
                {
                    const math::vec3 local{(corner & 1) != 0 ? box.max.x : box.min.x,
                                           (corner & 2) != 0 ? box.max.y : box.min.y,
                                           (corner & 4) != 0 ? box.max.z : box.min.z};
                    const math::vec4 transformed = world * math::vec4{local, 1.0f};
                    const math::vec3 point = k_gltf_to_engine * math::vec3{transformed.x, transformed.y, transformed.z};
                    bounds = has_bounds ? math::merge(bounds, point) : math::aabb{point, point};
                    has_bounds = true;
                }
            }
        }
        return has_bounds;
    }

    // The node in @p scene whose camera_component owns the proxy @p camera,
    // or null.
    runtime::node* find_camera_node(runtime::scene& scene, rendering_engine::camera_proxy_handle camera)
    {
        runtime::node* found = nullptr;
        scene.each<runtime::camera_component>(
            [&found, camera](runtime::node& holder, runtime::camera_component& component)
            {
                if (component.proxy() == camera)
                {
                    found = &holder;
                }
            });
        return found;
    }

    // The demo's root: owns the model loading in the background, spawns it
    // under its node once it is ready, and frames it with the rendering
    // camera once there is one. The spawned nodes are its descendants, so
    // they are freed before the model whose materials they draw with.
    struct gltf_showcase final : runtime::behavior
    {
        explicit gltf_showcase(std::shared_ptr<rendering_engine::gltf_asset> asset) : m_asset{std::move(asset)} {}

        // Spawns the model under @p root when its load resolves; the pending
        // spawn is this behaviour's, so it goes with the node.
        void spawn_when_ready(runtime::node& root)
        {
            m_spawn = runtime::instantiate_gltf_when_ready(m_asset,
                                                           root,
                                                           [this, &root](const std::vector<runtime::node*>&)
                                                           {
                                                               m_has_bounds = compute_bounds(m_asset->model, m_bounds);
                                                               if (m_has_bounds)
                                                               {
                                                                   stage(root);
                                                               }
                                                           });
        }

        void on_update(double delta_time) override
        {
            (void)delta_time;
            if (m_camera_placed || !m_has_bounds)
            {
                return;
            }
            // The camera comes from another module (camera_module); until
            // one is rendering there is nothing to place.
            runtime::scene* scene = owner().scene();
            rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
            const rendering_engine::camera_proxy_handle camera =
                world != nullptr ? world->active_camera() : rendering_engine::camera_proxy_handle{};
            if (!camera.valid())
            {
                return;
            }

            const math::vec3 center = m_bounds.center();
            const float radius = std::max(math::length(m_bounds.extents()), 0.05f);
            // Back off along -Y (in front of the converted model) and a little
            // up, far enough that the whole box fits a ~60 degree view.
            const float distance = radius * 2.2f;
            const math::vec3 eye = center + math::vec3{0.0f, -distance, distance * 0.35f};

            // A camera views from its node's pose (a fly camera reads it back
            // every frame), so place the node, in whichever loaded scene it is.
            runtime::scene_manager& scenes = *runtime::current_engine().scenes;
            runtime::node* rig = nullptr;
            for (std::size_t index = 0; index < scenes.scene_count() && rig == nullptr; ++index)
            {
                rig = find_camera_node(scenes.scene_at(index), camera);
            }
            if (rig != nullptr)
            {
                rig->set_world_position(eye);
                rig->look_at(center);
            }
            m_camera_placed = true;
        }

    private:
        // Puts a ground plane under the model's bounds and a shadow-casting
        // point light and spot light in front of it, left and right, all
        // scaled to the bounds, as children of @p root.
        void stage(runtime::node& root)
        {
            runtime::scene* scene = root.scene();
            if (scene == nullptr)
            {
                return;
            }
            runtime::engine& engine = runtime::current_engine();
            const math::vec3 center = m_bounds.center();
            const float radius = std::max(math::length(m_bounds.extents()), 0.05f);

            m_ground_material = engine.renderer->create_standard_material();
            m_ground_material->set_base_color(assets::color{110, 112, 118, 255});
            m_ground_material->set_metalness(0.0f);
            m_ground_material->set_roughness(0.95f);
            runtime::node& ground = scene->create_node("ground", &root);
            ground.set_world_position(math::vec3{center.x, center.y, m_bounds.min.z});
            const float ground_size = radius * 8.0f;
            ground.add_component(
                runtime::mesh_component{m_ground_material.get(),
                                        engine.assets->get_or_create_mesh(assets::mesh_generators::plane{
                                            .width = ground_size, .height = ground_size})});

            // The attenuation scales with the model, so the lights fall off
            // over the same share of it whatever its size.
            const float falloff = 1.0f / (radius * radius);

            auto lamp_light = std::make_unique<rendering_engine::point_light>();
            lamp_light->color = math::vec3{1.0f, 0.75f, 0.5f};
            lamp_light->intensity = 6.0f;
            lamp_light->range = radius * 6.0f;
            lamp_light->quadratic_attenuation = falloff;
            lamp_light->cast_shadow = true;
            runtime::node& lamp = scene->create_node("lamp", &root);
            lamp.set_world_position(center + radius * math::vec3{-1.2f, -0.5f, 0.8f});
            lamp.add_component(runtime::light_component{std::move(lamp_light)});

            auto spot_light = std::make_unique<rendering_engine::spot_light>();
            spot_light->color = math::vec3{0.55f, 0.7f, 1.0f};
            spot_light->intensity = 10.0f;
            spot_light->range = radius * 8.0f;
            spot_light->quadratic_attenuation = falloff;
            spot_light->outer_angle = 0.7f;
            spot_light->inner_angle = 0.5f;
            spot_light->cast_shadow = true;
            runtime::node& spot = scene->create_node("spot", &root);
            spot.set_world_position(center + radius * math::vec3{1.4f, -0.7f, 1.5f});
            spot.look_at(center);
            spot.add_component(runtime::light_component{std::move(spot_light)});
        }

        std::shared_ptr<rendering_engine::gltf_asset> m_asset;
        std::unique_ptr<rendering_engine::standard_material> m_ground_material;
        runtime::system_registration m_spawn;
        math::aabb m_bounds{};
        bool m_has_bounds{false};
        bool m_camera_placed{false};
    };
} // namespace

GAME_MODULE()
{
    const char* path = std::getenv("ALPHAENGINE_GLTF");
    if (path == nullptr || *path == '\0')
    {
        LOG_WRN("gltf_demo_module: set ALPHAENGINE_GLTF to a .gltf / .glb path to load a model");
        return;
    }

    // Parsed, decoded and built on the worker pool; the uploads and the
    // materials follow on the main thread in the asset cache's pump, and the
    // showcase spawns the nodes on the first tick after that. A load that
    // fails is logged by the cache and spawns nothing.
    std::shared_ptr<rendering_engine::gltf_asset> model = runtime::current_engine().assets->load_gltf_async(path);

    // The model goes into a scene of its own, which the engine unloads on
    // shutdown: the spawned nodes first, then the showcase holding the model
    // whose materials they drew with, all before the renderer tears down.
    runtime::scene& demo = runtime::current_engine().scenes->load("gltf_demo", runtime::load_mode::additive);
    runtime::node& root = demo.create_node("gltf_demo");
    gltf_showcase* showcase = runtime::add_behavior<gltf_showcase>(root, std::move(model));
    if (showcase == nullptr)
    {
        return;
    }
    showcase->spawn_when_ready(root);

    auto ambient = std::make_unique<rendering_engine::ambient_light>();
    ambient->color = math::vec3{1.0f, 1.0f, 1.0f};
    ambient->intensity = 0.25f;
    root.add_component(runtime::light_component{std::move(ambient)});

    // Key light from above and in front (the file's front faces -Y once
    // converted), tilted so surfaces facing the camera are lit. The light
    // component keeps its direction on the node's forward (+X) axis.
    auto sun_light = std::make_unique<rendering_engine::directional_light>();
    sun_light->color = math::vec3{1.0f, 0.97f, 0.92f};
    sun_light->intensity = 2.0f;
    sun_light->cast_shadow = true;
    runtime::node& sun = demo.create_node("sun", &root);
    sun.look_at(sun.world_position() + math::normalize(math::vec3{0.3f, 0.6f, -0.75f}));
    sun.add_component(runtime::light_component{std::move(sun_light)});
}
