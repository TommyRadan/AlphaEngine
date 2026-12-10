// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gltf_instantiate.hpp
 * @brief Spawns an imported glTF model as scene-graph nodes.
 */

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/scheduler.hpp>

namespace runtime
{
    struct node;

    /**
     * @brief The skeleton @ref instantiate_gltf poses a model by: one joint
     *        per node of @p document (joint k is node k, its bind pose the
     *        node's TRS in the file's space), one skin per glTF skin and the
     *        document's humanoid and face rigs; null when the file has no
     *        skins, animations or face, so nothing would pose it.
     */
    ALPHA_API std::shared_ptr<const animation::skeleton> gltf_skeleton(const assets::gltf_document& document);

    /**
     * @brief One clip per animation of @p document, with its events, over the
     *        joints of @ref gltf_skeleton: what @ref instantiate_gltf hands the
     *        model's animator, and what another skeleton retargets a model's
     *        clips from (@ref animator_component::retarget_clips).
     */
    ALPHA_API std::vector<std::shared_ptr<const animation::animation_clip>>
    gltf_clips(const assets::gltf_document& document);

    /**
     * @brief Creates one @ref node per glTF node reachable from
     *        @p model's roots, parented under @p parent, drawing its
     *        primitives through @ref mesh_component.
     *
     * Each node takes the glTF node's name and local TRS. A node with one
     * primitive carries the @ref mesh_component itself; a node with several
     * gets one child node per primitive (named @c "<node>/primitive<k>"),
     * since a node holds at most one component of a type. A primitive with
     * morph targets starts at its glTF node's default weights. Primitives draw
     * their uploaded mesh (@c gltf_model::meshes) with
     * @c gltf_model::materials of their material, or the model's
     * @c gltf_model::default_material when they name none.
     *
     * glTF is +Y up and the engine +Z up, so every root node's pose is
     * pre-rotated +90 degrees about X (glTF +Y becomes +Z, glTF +Z — the
     * asset's front — becomes -Y) and imported assets stand upright. A pure
     * rotation commutes past a translation, so this folds into the root's
     * own TRS and no extra node is inserted.
     *
     * The conversion fixes the up axis only. An asset's front ends up facing
     * -Y rather than the engine's +X forward (core/math/math.hpp), which a
     * mesh does not care about; a glTF camera or KHR light, which looks down
     * its node's -Z (engine +Y after the conversion), would need a further
     * local rotation onto +X. Neither is instantiated today; when they are,
     * that rotation belongs here beside the root pre-rotation, not in the
     * components.
     *
     * A skinned primitive of a node with a skin draws with the model's
     * skinned material twin. When the model has animations or skinned
     * meshes, the first spawned root also gets an @ref animator_component
     * over a @c runtime::animation::skeleton built from the document: one
     * joint per glTF node (its bind pose the node's TRS) carrying one skin
     * per glTF skin, with one clip per glTF animation. Every spawned node
     * is bound to its joint (a root through the same +90 degree turn),
     * every skinned mesh node to its skin, every mesh with morph targets to
     * its node's joint for the clips' weights, and the first clip, if any, is
     * started looping — call @c stop() or @c play() on the component to
     * change that. The animator is disabled along with that root node.
     *
     * The nodes are owned by @p parent's scene (made with
     * @c scene::create_node), and the returned vector names the spawned
     * root nodes. The mesh components draw with @p model's materials, so
     * the nodes must be gone before @p model is destroyed: @c destroy_node
     * the roots (a subtree goes with its root, and frees the animator's node
     * bindings along with it) or unload the scene first. @p parent must
     * belong to a scene, and that scene must not be mid-traversal (the
     * components could not be attached); otherwise nothing is spawned.
     */
    ALPHA_API std::vector<node*> instantiate_gltf(const rendering_engine::gltf_model& model, node& parent);

    /**
     * @brief The box around every primitive of @p model, as
     *        @ref instantiate_gltf places it under a parent at the origin:
     *        each primitive's bounds boxed through its node's file-space
     *        matrix and the +Y-up to +Z-up rotation, corner by corner. For
     *        framing a model; @c std::nullopt when it has no primitive with
     *        bounds.
     */
    ALPHA_API std::optional<core::math::aabb> gltf_model_bounds(const rendering_engine::gltf_model& model);

    /**
     * @brief Instantiates @p asset's model under @p parent through
     *        @ref instantiate_gltf as soon as it has loaded (see
     *        @c asset_cache::load_gltf_async).
     *
     * The check is a system of the scheduler of the engine whose scene
     * @p parent belongs to (@c runtime::services_of), in the @c update
     * stage before the scenes update (@c engine_order::gltf_spawn), which
     * runs outside every scene traversal, so the nodes can be created there,
     * and keeps running while the game is paused: an asset that is already
     * ready spawns on the next frame, one still loading on the first frame
     * after @c asset_cache::pump resolves it. @p on_spawned, when set, then
     * receives the spawned roots. A load that failed spawns nothing (the
     * cache logged why). Either way it happens once.
     *
     * @p parent is held by @ref node_handle: if it is destroyed before the
     * model has loaded, nothing is spawned (with a warning), even when a
     * later node takes its slot or its address. The returned registration is
     * the pending spawn (empty, with a warning, when @p parent's scene has
     * no engine): keep it alive as long as the spawn is wanted, and
     * destroy it to cancel. It holds @p asset until then;
     * as with @ref instantiate_gltf, the model must outlive the nodes
     * spawned from it.
     */
    ALPHA_API system_registration
    instantiate_gltf_when_ready(std::shared_ptr<const rendering_engine::gltf_asset> asset,
                                node& parent,
                                std::function<void(const std::vector<node*>& roots)> on_spawned = {});

    /**
     * @brief @ref instantiate_gltf_when_ready on @p systems rather than the
     *        scheduler of @p parent's engine.
     */
    ALPHA_API system_registration
    instantiate_gltf_when_ready(scheduler& systems,
                                std::shared_ptr<const rendering_engine::gltf_asset> asset,
                                node& parent,
                                std::function<void(const std::vector<node*>& roots)> on_spawned = {});
} // namespace runtime
