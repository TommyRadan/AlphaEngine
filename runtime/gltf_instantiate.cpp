// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/gltf_instantiate.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace runtime
{
    namespace
    {
        namespace math = core::math;

        // glTF is +Y up, right-handed; the engine is +Z up. Rotating +90
        // degrees about X maps glTF +Y to +Z (up) and glTF +Z (the asset's
        // front) to -Y, so imported assets stand upright. Applied to each
        // root node's pose: a pure rotation R commutes past a translation as
        // R * T(t) = T(R t) * R, so the root's TRS becomes (R t, R q, s) and
        // no extra node is inserted.
        constexpr float k_half_sqrt2 = 0.70710678118f;
        constexpr math::quat k_gltf_to_engine{k_half_sqrt2, k_half_sqrt2, 0.0f, 0.0f};

        rendering_engine::material* material_for(const rendering_engine::gltf_model& model, std::size_t index)
        {
            if (index != assets::gltf_npos && index < model.materials.size() && model.materials[index] != nullptr)
            {
                return model.materials[index].get();
            }
            return model.default_material.get();
        }

        // The skinning twin of material_for, or null when the model has none.
        rendering_engine::material* skinned_material_for(const rendering_engine::gltf_model& model, std::size_t index)
        {
            if (index == assets::gltf_npos)
            {
                return model.skinned_default_material.get();
            }
            return index < model.skinned_materials.size() ? model.skinned_materials[index].get() : nullptr;
        }

        // The skeleton over every node of @p document (joint k is node k,
        // its bind pose the node's TRS) with one skin per glTF skin, or null
        // when the file has neither skins nor animations, so nothing would
        // pose it.
        std::shared_ptr<const animation::skeleton> make_skeleton(const assets::gltf_document& document)
        {
            if (document.skins.empty() && document.animations.empty())
            {
                return nullptr;
            }

            std::vector<animation::skeleton_joint> joints(document.nodes.size());
            for (std::size_t k = 0; k < document.nodes.size(); ++k)
            {
                const assets::gltf_node& node = document.nodes[k];
                joints[k].name = node.name;
                joints[k].parent = node.parent == assets::gltf_npos ? animation::no_joint : node.parent;
                joints[k].bind_pose = math::trs{node.translation, node.rotation, node.scale};
            }

            // The skeleton pads absent inverse bind matrices with identity.
            std::vector<animation::skeleton_skin> skins(document.skins.size());
            for (std::size_t s = 0; s < document.skins.size(); ++s)
            {
                const assets::gltf_skin& source = document.skins[s];
                skins[s].name = source.name;
                skins[s].joints.reserve(source.joints.size());
                for (const std::size_t joint : source.joints)
                {
                    skins[s].joints.push_back(joint == assets::gltf_npos ? animation::no_joint : joint);
                }
                skins[s].inverse_bind_matrices = source.inverse_bind_matrices;
            }
            return std::make_shared<const animation::skeleton>(std::move(joints), std::move(skins));
        }

        // One clip per glTF animation, whose tracks drive the skeleton
        // joints of make_skeleton (so node indices).
        std::vector<std::shared_ptr<const animation::animation_clip>> make_clips(const assets::gltf_document& document)
        {
            std::vector<std::shared_ptr<const animation::animation_clip>> clips;
            clips.reserve(document.animations.size());
            for (const assets::gltf_animation& source : document.animations)
            {
                std::vector<animation::joint_track> tracks;
                tracks.reserve(source.tracks.size());
                for (const assets::gltf_node_track& track : source.tracks)
                {
                    tracks.push_back(animation::joint_track{
                        track.node, track.translation, track.rotation, track.scale, track.weights});
                }
                std::vector<animation::clip_event> events;
                events.reserve(source.events.size());
                for (const assets::gltf_animation_event& event : source.events)
                {
                    events.push_back(animation::clip_event{event.time, event.name, event.data});
                }
                clips.push_back(std::make_shared<const animation::animation_clip>(
                    source.name, std::move(tracks), std::move(events)));
            }
            return clips;
        }

        // What the spawn walk records for the animator: the node spawned for
        // each glTF node, which of them are roots (and so carry the up-axis
        // turn), and the nodes drawing a skinned primitive of each glTF node.
        struct spawn_context
        {
            const rendering_engine::gltf_model& model;
            const assets::gltf_document& document;
            std::shared_ptr<const animation::skeleton> skeleton;
            runtime::scene& scene;
            std::vector<node*>& roots;
            std::vector<bool> visited;
            std::vector<node*> spawned;
            std::vector<bool> is_root;
            std::vector<std::vector<node*>> skinned_meshes;
            std::vector<std::vector<node*>> morphed_meshes;

            spawn_context(const rendering_engine::gltf_model& in_model,
                          runtime::scene& in_scene,
                          std::vector<node*>& in_roots)
                : model{in_model}, document{in_model.document}, skeleton{make_skeleton(in_model.document)},
                  scene{in_scene}, roots{in_roots}, visited(in_model.document.nodes.size(), false),
                  spawned(in_model.document.nodes.size(), nullptr), is_root(in_model.document.nodes.size(), false),
                  skinned_meshes(in_model.document.nodes.size()), morphed_meshes(in_model.document.nodes.size())
            {
            }
        };

        // Gives @p target the mesh component drawing primitive @p index of
        // glTF node @p source_index. A skinned primitive of a node with a skin
        // draws with the skinned material and is recorded for the animator.
        void attach_primitive(spawn_context& ctx, std::size_t source_index, std::size_t index, node& target)
        {
            const rendering_engine::gltf_model& model = ctx.model;
            if (index >= model.meshes.size() || model.meshes[index] == nullptr)
            {
                return;
            }
            const std::shared_ptr<rendering_engine::mesh_asset>& mesh = model.meshes[index];
            const std::size_t material_index = ctx.document.primitives[index].material;
            const std::size_t skin = ctx.document.nodes[source_index].skin;
            const bool skinned = mesh->format == assets::vertex_format::position_uv_normal_tangent_skin &&
                                 skin != assets::gltf_npos && ctx.skeleton != nullptr &&
                                 skin < ctx.skeleton->skins().size();
            rendering_engine::material* material = skinned ? skinned_material_for(model, material_index) : nullptr;
            if (material == nullptr)
            {
                material = material_for(model, material_index);
            }
            else
            {
                ctx.skinned_meshes[source_index].push_back(&target);
            }
            if (material == nullptr)
            {
                LOG_WRN("gltf: node '%s' has no material to draw primitive %zu with; skipped",
                        target.name().c_str(),
                        index);
                return;
            }
            mesh_component component{material, mesh};
            if (mesh->morph_target_count > 0)
            {
                // The node's default weights, until code or a clip moves them.
                component.set_morph_weights(ctx.document.nodes[source_index].weights);
                ctx.morphed_meshes[source_index].push_back(&target);
            }
            target.add_component<mesh_component>(std::move(component));
        }

        void spawn(spawn_context& ctx, std::size_t index, node& parent, bool is_root)
        {
            const assets::gltf_document& document = ctx.document;
            if (index >= document.nodes.size())
            {
                LOG_WRN("gltf: node index %zu is out of range; skipped", index);
                return;
            }
            if (ctx.visited[index])
            {
                LOG_WRN("gltf: node '%s' is reachable twice (a cycle or a shared child); skipped",
                        document.nodes[index].name.c_str());
                return;
            }
            ctx.visited[index] = true;

            const assets::gltf_node& source = document.nodes[index];
            // Created linked under the parent, so the node carries the
            // scene's component store before any mesh component is attached.
            node& current = ctx.scene.create_node(source.name, &parent);

            math::vec3 position = source.translation;
            math::quat rotation = source.rotation;
            if (is_root)
            {
                position = k_gltf_to_engine * position;
                rotation = k_gltf_to_engine * rotation;
                ctx.roots.push_back(&current);
            }
            current.transform.set_position(position);
            current.transform.set_quaternion(rotation);
            current.transform.set_scale(source.scale);
            ctx.spawned[index] = &current;
            ctx.is_root[index] = is_root;

            if (source.primitives.size() == 1)
            {
                attach_primitive(ctx, index, source.primitives[0], current);
            }
            else
            {
                // A node holds one component per type, so several primitives
                // fan out into one child each.
                for (std::size_t k = 0; k < source.primitives.size(); ++k)
                {
                    node& child = ctx.scene.create_node(source.name + "/primitive" + std::to_string(k), &current);
                    attach_primitive(ctx, index, source.primitives[k], child);
                }
            }

            for (const std::size_t child : source.children)
            {
                spawn(ctx, child, current, false);
            }
        }

        // Puts an animator on the first spawned root when the model has clips
        // or skinned meshes: every spawned node follows its joint (the roots
        // through the up-axis turn), every skinned mesh takes its skin's
        // palette, and the first clip starts looping.
        void attach_animator(spawn_context& ctx)
        {
            const assets::gltf_document& document = ctx.document;
            const bool has_skinned_mesh = std::any_of(ctx.skinned_meshes.begin(),
                                                      ctx.skinned_meshes.end(),
                                                      [](const std::vector<node*>& meshes) { return !meshes.empty(); });
            if (ctx.skeleton == nullptr || ctx.roots.empty() || (document.animations.empty() && !has_skinned_mesh))
            {
                return;
            }

            animator_component animator{ctx.skeleton, make_clips(document)};
            for (std::size_t k = 0; k < ctx.spawned.size(); ++k)
            {
                if (ctx.spawned[k] != nullptr)
                {
                    animator.bind_node(k, *ctx.spawned[k], ctx.is_root[k] ? k_gltf_to_engine : math::quat{});
                }
                for (node* mesh : ctx.skinned_meshes[k])
                {
                    animator.bind_skin(document.nodes[k].skin, k, *mesh);
                }
                for (node* mesh : ctx.morphed_meshes[k])
                {
                    animator.bind_morph(k, *mesh);
                }
            }
            if (!document.animations.empty())
            {
                animator.play(std::size_t{0});
            }
            ctx.roots.front()->add_component<animator_component>(std::move(animator));
        }
    } // namespace

    std::vector<node*> instantiate_gltf(const rendering_engine::gltf_model& model, node& parent)
    {
        std::vector<node*> roots;
        runtime::scene* scene = parent.scene();
        if (scene == nullptr)
        {
            LOG_ERR("gltf: the parent node belongs to no scene; nothing instantiated");
            return roots;
        }
        if (scene->is_traversing())
        {
            LOG_ERR("gltf: the parent's scene is mid-traversal; instantiate from outside its update");
            return roots;
        }

        spawn_context ctx{model, *scene, roots};
        for (const std::size_t root : model.document.root_nodes)
        {
            spawn(ctx, root, parent, true);
        }
        attach_animator(ctx);
        return roots;
    }

    system_registration instantiate_gltf_when_ready(std::shared_ptr<const rendering_engine::gltf_asset> asset,
                                                    node& parent,
                                                    std::function<void(const std::vector<node*>& roots)> on_spawned)
    {
        const engine_services* services = services_of(parent);
        if (services == nullptr || services->systems == nullptr)
        {
            LOG_WRN("runtime::instantiate_gltf_when_ready: the parent's scene has no engine to schedule the spawn on");
            return {};
        }
        return instantiate_gltf_when_ready(*services->systems, std::move(asset), parent, std::move(on_spawned));
    }

    system_registration instantiate_gltf_when_ready(scheduler& systems,
                                                    std::shared_ptr<const rendering_engine::gltf_asset> asset,
                                                    node& parent,
                                                    std::function<void(const std::vector<node*>& roots)> on_spawned)
    {
        if (asset == nullptr)
        {
            return {};
        }
        const node_handle target = parent.handle();
        bool handled = false;
        return systems.add(
            stage::update,
            "gltf_spawn",
            [asset = std::move(asset), target, on_spawned = std::move(on_spawned), handled](const frame_time&) mutable
            {
                if (handled || asset->state == rendering_engine::gltf_asset::load_state::loading)
                {
                    return;
                }
                handled = true;
                if (!asset->is_ready())
                {
                    LOG_WRN("gltf: the model did not load (%s); nothing instantiated", asset->error.c_str());
                    return;
                }
                node* spawn_parent = target.get();
                if (spawn_parent == nullptr)
                {
                    LOG_WRN("gltf: the parent node was destroyed before the model loaded; nothing instantiated");
                    return;
                }
                const std::vector<node*> roots = instantiate_gltf(asset->model, *spawn_parent);
                if (on_spawned)
                {
                    on_spawned(roots);
                }
            },
            system_options{.order = engine_order::gltf_spawn, .while_paused = true});
    }

    std::optional<math::aabb> gltf_model_bounds(const rendering_engine::gltf_model& model)
    {
        const assets::gltf_document& document = model.document;
        const auto local_matrix = [](const assets::gltf_node& node)
        { return math::translate(node.translation) * math::to_mat4(node.rotation) * math::scale(node.scale); };
        std::optional<math::aabb> bounds;
        for (std::size_t n = 0; n < document.nodes.size(); ++n)
        {
            if (document.nodes[n].primitives.empty())
            {
                continue;
            }
            // The node's matrix in the file's own (+Y up) space, composed up the parent chain.
            math::mat4 world = local_matrix(document.nodes[n]);
            for (std::size_t parent = document.nodes[n].parent; parent != assets::gltf_npos;
                 parent = document.nodes[parent].parent)
            {
                world = local_matrix(document.nodes[parent]) * world;
            }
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
                    bounds = bounds.has_value() ? math::merge(*bounds, point) : math::aabb{point, point};
                }
            }
        }
        return bounds;
    }
} // namespace runtime
