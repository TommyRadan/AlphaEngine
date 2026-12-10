// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mesh_proxy.hpp
 * @brief The renderer's copy of one drawn mesh: what it draws, where, and the
 *        instance, joint and morph-weight data captured for it.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <assets/lightmap.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    struct material;
    struct mesh_asset;

    /**
     * @brief One record of an instanced draw's per-instance vertex stream:
     *        the instance's world transform (four vec4 columns) and its tint.
     *
     * The layout the instanced material's slot-1 vertex attributes read,
     * 80 bytes with no trailing padding.
     */
    struct mesh_instance
    {
        core::math::mat4 model{};
        core::math::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    };

    static_assert(sizeof(mesh_instance) == 80, "an instance record is a mat4 and a vec4");

    /**
     * @brief What one instance of a GPU-animated instanced draw plays: a
     *        clip of the draw's animation texture
     *        (assets/animation_texture.hpp), a second clip it blends toward,
     *        and the box its poses keep within.
     *
     * A clip is four floats (@ref make_instance_clip in
     * animated_instances.hpp): its first row of the texture, its rows
     * (negative for a clip that holds its last frame rather than looping),
     * the rows a second of the material's animation time plays, and its
     * frame at animation time 0. The vertex stage
     * finds each clip's row from the time alone, so an instance that keeps
     * playing is never written again.
     *
     * The renderer uploads it after the instance's @ref mesh_instance, one
     * 144-byte record per instance (@ref animated_instance_stride), and
     * writes the draw's vertex base into @c bounds_max.w.
     */
    struct instance_animation
    {
        core::math::vec4 clip{0.0f, 2.0f, 0.0f, 0.0f};
        core::math::vec4 blend_clip{0.0f, 2.0f, 0.0f, 0.0f};
        // The box, in the instance's own space, around every pose of its
        // clips, which the GPU culling tests it by (xyz); w of the minimum
        // is the blend toward @ref blend_clip, 0 playing @ref clip alone.
        core::math::vec4 bounds_min{};
        core::math::vec4 bounds_max{};
    };

    static_assert(sizeof(instance_animation) == 64, "an instance's animation is four vec4s");

    /** @brief The stride of a GPU-animated draw's instance records: a @ref mesh_instance, then its @ref
     * instance_animation. */
    inline constexpr uint32_t animated_instance_stride =
        static_cast<uint32_t>(sizeof(mesh_instance) + sizeof(instance_animation));

    static_assert(animated_instance_stride == 144, "an animated instance record is nine vec4s");

    /**
     * @brief The arguments of one indexed-indirect draw, in the five-uint32
     *        layout of Vulkan's @c VkDrawIndexedIndirectCommand that
     *        @c gpu::render_pass_encoder::draw_indexed_indirect reads.
     */
    struct mesh_indirect_args
    {
        uint32_t index_count{0};
        uint32_t instance_count{0};
        uint32_t first_index{0};
        uint32_t base_vertex{0};
        uint32_t base_instance{0};

        friend bool operator==(const mesh_indirect_args&, const mesh_indirect_args&) = default;
    };

    static_assert(sizeof(mesh_indirect_args) == 20, "an indirect record is five uint32s");

    /**
     * @brief What a mesh proxy draws and how it takes part in the frame —
     *        everything but its placement.
     *
     * The geometry and the material are resources, shared by reference; the
     * rest is plain data. Whoever owns the proxy writes it with
     * @ref render_world::set_mesh_source when any of it changes.
     */
    struct mesh_description
    {
        // The uploaded geometry the draw binds, or null to draw nothing.
        std::shared_ptr<const mesh_asset> mesh;

        // The material the draw uses, not owned; its owner keeps it alive
        // for as long as a proxy names it.
        material* mat{nullptr};

        // The geometry's box — in object space when @ref placed, in world
        // space otherwise — or none, for geometry that is never culled.
        std::optional<core::math::aabb> bounds;

        // For a draw without indices: how many vertices of @ref mesh it
        // draws, when not all of them.
        std::optional<uint32_t> vertex_count;

        // Layer bits the proxy belongs to (see @ref layer_default).
        uint32_t layer_mask{layer_default};

        // Whether the shadow passes draw it as an occluder.
        bool casts_shadow{true};

        // Whether the debug-overlay pass draws it, always on top and never
        // culled, instead of the scene, depth pre-pass and shadow passes.
        bool overlay{false};

        // Whether the geometry is placed by the proxy's world matrix. An
        // instanced draw carries world transforms per instance instead, and
        // ignores the proxy's placement.
        bool placed{true};

        // Whether the proxy draws its instance snapshot
        // (@ref mesh_proxy::instances) as one indexed-indirect draw.
        bool instanced{false};

        // For an instanced draw: the distance from the camera, in metres,
        // past which the scene pass's GPU culling drops an instance
        // (passes/instance_culling.hpp), measured to the nearest point of
        // the instance's box; 0 for none.
        float instance_cull_distance{0.0f};

        // For an instanced draw: the box, in an instance's own space, the
        // GPU culling tests each instance by in place of the geometry's
        // bounds, for a material that moves its vertices beyond them (a
        // billboard turning to face the camera); none for the geometry's.
        std::optional<core::math::aabb> instance_bounds;

        // Whether the geometry's vertex format is checked against the
        // material's before anything is drawn (see @ref validate_vertex_format).
        bool check_format{true};

        // The baked lightmap the mesh is drawn with, or null, and the scale
        // (xy) and offset (zw) that place its geometry's lightmap UVs in it
        // (lighting/baked_lighting.hpp).
        std::shared_ptr<const assets::lightmap> lightmap;
        core::math::vec4 lightmap_scale_offset{1.0f, 1.0f, 0.0f, 0.0f};

        // Labels the proxy in log lines.
        const char* name{"mesh"};
    };

    /**
     * @brief An instanced proxy's per-instance data, captured from its source
     *        by the render extraction: every record slot, the indirect
     *        arguments of the draw (which carry how many of them are drawn),
     *        and which records changed since the renderer last uploaded them.
     */
    struct mesh_instances
    {
        // One record per instance slot (the source's capacity).
        std::vector<mesh_instance> records;

        // For a GPU-animated draw, one animation per record, uploaded after
        // it (@ref animated_instance_stride); empty for any other draw.
        std::vector<instance_animation> animations;

        // The draw's arguments; its instance count is how many records,
        // from the front of @ref records, are drawn.
        mesh_indirect_args args{};

        // Records written since the renderer last uploaded them:
        // [dirty_begin, dirty_end), empty when equal.
        uint32_t dirty_begin{0};
        uint32_t dirty_end{0};
    };

    /**
     * @brief Everything the renderer reads about one drawn mesh.
     *
     * Owned by a @ref render_world and written only through its API: the
     * description (@ref render_world::set_mesh_source), the placement
     * (@ref render_world::set_mesh_world, which keeps @ref normal,
     * @ref mirrored and @ref world_bounds consistent with @ref world), the
     * visibility, the instance snapshot, the joint palette and the morph
     * weights (@ref render_world::set_mesh_morph_weights). The passes
     * build their draws from it and nothing else.
     */
    struct mesh_proxy
    {
        mesh_description source;

        // The world matrix the geometry is placed by, and its normal matrix
        // (see @ref normal_matrix), which its draw record carries.
        core::math::mat4 world{};
        core::math::mat4 normal{};

        // Whether @ref world reverses triangle winding (a negative
        // determinant), so the draw uses the material's clockwise-front-face
        // variant.
        bool mirrored{false};

        // @ref mesh_description::bounds in world space; meaningful only when
        // the description has bounds.
        core::math::aabb world_bounds{};

        // The box every pass culls the proxy by, and whether it has one: the
        // world bounds, or for a proxy whose material skins its vertices the
        // box of its per-joint bounds under the current palette
        // (@ref skinned_bounds). Derived by @ref render_world::update_spatial_index,
        // which indexes the proxy under it; a proxy without one is never
        // culled.
        core::math::aabb cull_bounds{};
        bool cull_bounded{false};

        // Whether the proxy is drawn at all; a hidden proxy keeps its place
        // in the draw order.
        bool visible{true};

        // Whether the geometry's vertex format suits the material (always
        // true when the description skips the check), and whether a mismatch
        // has been reported for the current geometry and material.
        bool format_ok{true};
        bool format_reported{false};

        // The instanced draw's per-instance data; empty otherwise.
        mesh_instances instances;

        // The joint palette a skinning material draws the geometry with, one
        // matrix per joint, and a stamp that advances with every write.
        std::vector<core::math::mat4> joints;
        uint64_t joints_revision{0};

        // The weights the geometry's morph targets are blended with before
        // it is drawn (morph_deformer.hpp), one per target in target order,
        // a missing one counting as 0, and a stamp that advances with every
        // write. Ignored for geometry without targets, and for an instanced
        // proxy, which draws its geometry's buffer for every instance.
        std::vector<float> morph_weights;
        uint64_t morph_revision{0};

        // The motion history the velocity pass reprojects through: the
        // world matrix and the joint palette (with the stamp of the palette
        // it copies) the proxy was drawn with in the last frame the renderer
        // built, which @ref mesh_draw_builder advances after each build.
        // The extraction writes @ref world only when the node's world
        // version moves, so an unmoved proxy keeps
        // @ref previous_world == @ref world and reports no motion. Until
        // the first build (@ref has_history false) the proxy has no
        // previous frame, and its first frame reports none.
        core::math::mat4 previous_world{};
        std::vector<core::math::mat4> previous_joints;
        uint64_t previous_joints_revision{0};
        bool has_history{false};
    };

    /**
     * @brief World box of a skinned proxy's geometry under its current joint
     *        palette (@ref mesh_proxy::joints).
     *
     * The box @c assets::compute_skinned_bounds derives from the geometry's
     * per-joint bind-pose boxes (@ref mesh_asset::joint_bounds), placed by
     * the proxy's world matrix: conservative, so it never clips the posed
     * mesh. False, leaving @p bounds alone, when the proxy has no geometry,
     * no palette, or geometry without per-joint boxes.
     */
    ALPHA_API bool skinned_bounds(const mesh_proxy& proxy, core::math::aabb& bounds);
} // namespace rendering_engine
