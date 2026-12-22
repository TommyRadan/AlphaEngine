// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file draw_data.hpp
 * @brief The per-draw record every placed 3D draw reads from the frame's
 *        draw-data buffer (shaders/include/per_draw.hlsli), the draw index
 *        that selects it, and the helpers that build and bind them.
 *
 * The renderer's @ref mesh_draw_builder writes one @ref gpu_draw_data per
 * drawable mesh draw of the frame into one storage buffer, in the order it
 * builds the draws, and the joint palettes of the skinned ones into a
 * second; both sit in the one **draw-data group** every 3D material and
 * every shadow pipeline binds at slot 1 (@ref draw_data_layout_descriptor).
 * A draw hands its shader the index of its record as a four-byte push
 * constant (@ref draw_item::draw_index, pushed by @ref bind_per_draw), so
 * the per-draw state a pass changes between draws is that one word.
 *
 * The record carries the model matrix, its normal matrix (the inverse-
 * transpose of the model's upper-left 3x3, computed here so no vertex
 * shader runs an @c inverse() per vertex), the model matrix of the
 * previous frame, for the motion vectors, and where the draw's current and
 * previous joint palettes start in the joint buffer. The same pass over the
 * matrix also tells whether the transform mirrors — a negative determinant
 * reverses every triangle's winding — which a mesh proxy records, for
 * @ref draw_item::mirrored, so the pass can draw it with the material's
 * clockwise-front-face pipeline variant instead of culling its outside.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/pipeline.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct render_pass_encoder;
    } // namespace gpu
    struct draw_item;

    // Bits of @ref gpu_draw_data::flags.
    namespace draw_data_flags
    {
        // The draw skins its vertices by its joint palettes.
        inline constexpr uint32_t skinned = 1u << 0;
        // The draw moved since the previous frame: its previous model
        // matrix or its previous palette differs from the current one.
        inline constexpr uint32_t moved = 1u << 1;
        // The draw reads its diffuse ambient from a lightmap, which the
        // record's lightmap fields place (lighting/baked_lighting.hpp).
        inline constexpr uint32_t lightmapped = 1u << 2;
        // The bits from here up hold the slot of the draw's material in its
        // template's record table (material::record_slot), which a template
        // drawing by index reads its instance's record at.
        inline constexpr uint32_t material_shift = 8;
        inline constexpr uint32_t max_material_slot = (1u << (32 - material_shift)) - 1;
    } // namespace draw_data_flags

    /**
     * @brief Where a draw finds its baked lighting, as its draw record carries
     *        it (lighting/baked_lighting.hpp).
     */
    struct baked_lighting_placement
    {
        /** @brief The page of the lightmap array the draw's lightmap is in. */
        uint32_t page{0};
        /** @brief The page's last mip level the lightmap fills; the draw samples no smaller one. */
        uint32_t max_level{0};
        /**
         * @brief What the draw adds to its vertex index to find its lightmap
         *        UV, in UVs, in the baked lighting data: where its geometry's
         *        run starts, less the base vertex where the device's vertex
         *        index includes it.
         */
        uint32_t uv_base{0};
        /** @brief The lightmap UV's scale (xy) and offset (zw) onto the page, the proxy's own folded in. */
        core::math::vec4 scale_offset{1.0f, 1.0f, 0.0f, 0.0f};
        /**
         * @brief The share of the page's side the lightmap fills, from its
         *        corner: the draw keeps its samples inside that square.
         */
        float fill{1.0f};

        friend bool operator==(const baked_lighting_placement&, const baked_lighting_placement&) = default;
    };

    /**
     * @brief One draw's record in the draw-data buffer, in the std430
     *        layout of @c DrawData in shaders/include/per_draw.hlsli.
     *
     * @ref normal holds the 3x3 normal matrix in its upper-left, identity
     * elsewhere, widened so the shader reads it as @c mat3(normalMatrix).
     * @ref first_joint and @ref previous_first_joint index the joint buffer
     * (in matrices) where a skinned draw's current and previous palettes of
     * @ref joint_count matrices start; a draw without a previous palette
     * repeats its current one. @ref flags holds the @ref draw_data_flags
     * bits below @c material_shift and the draw's material slot above
     * (@ref draw_material_slot); the lightmap fields place a lightmapped draw's
     * lightmap. 240 bytes, a multiple of 16, so the array
     * has no padding between records.
     */
    struct gpu_draw_data
    {
        core::math::mat4 model;
        core::math::mat4 normal;
        core::math::mat4 previous_model;
        uint32_t first_joint{0};
        uint32_t previous_first_joint{0};
        uint32_t joint_count{0};
        uint32_t flags{0};
        // A lightmapped draw's lightmap UV scale (xy) and offset (zw) onto
        // its page, its page and the last mip level the lightmap fills, what
        // it adds to its vertex index to find its lightmap UV in the baked
        // lighting data, and the share of the page the lightmap fills
        // (@ref baked_lighting_placement).
        core::math::vec4 lightmap_scale_offset{1.0f, 1.0f, 0.0f, 0.0f};
        uint32_t lightmap_page{0};
        uint32_t lightmap_max_level{0};
        uint32_t lightmap_uv_base{0};
        float lightmap_fill{1.0f};

        // Whether two records draw the same: every field by value, so the
        // sign of a zero does not count.
        bool operator==(const gpu_draw_data&) const noexcept = default;
    };

    static_assert(sizeof(gpu_draw_data) == 240, "a draw record is three mat4s, a uvec4, a vec4 and a uvec4");
    static_assert(sizeof(gpu_draw_data) % 16 == 0, "draw records must pack in a std430 array");

    // std430 stride of one joint-palette entry: a column-major mat4.
    constexpr size_t joint_matrix_size = sizeof(core::math::mat4);
    static_assert(joint_matrix_size == 64, "a joint matrix must be one std430 mat4");

    // The draw index of a draw that reads no record (a UI quad group).
    inline constexpr uint32_t no_draw_index = std::numeric_limits<uint32_t>::max();

    // The push constant a draw hands its shader: the index of its record.
    struct per_draw_push
    {
        uint32_t draw_index{0};
    };

    static_assert(sizeof(per_draw_push) <= gpu::min_push_constants_size,
                  "the draw index must fit the push constants every device has");

    // The push-constant range the draw index occupies: offset 0, four bytes,
    // visible to the vertex and fragment stages (the infinite grid reads the
    // model matrix in its fragment stage). Every material template's
    // pipelines declare it whether or not their shaders read it, so the
    // pipelines a pass switches between keep the same layout for the
    // per-frame group it binds once; the shadow and velocity pipelines
    // declare it too.
    ALPHA_API gpu::push_constant_range per_draw_push_constant_range();

    // Push @p item's draw index (@ref draw_item::draw_index), if it has
    // one, for the draw recorded next.
    ALPHA_API void push_draw_index(gpu::render_pass_encoder& encoder, const draw_item& item);

    // Record @p item's per-draw state ahead of its draw: push its draw index
    // (@ref push_draw_index), then bind its per-draw group at @p slot unless
    // it is @p bound, the group the walk last bound there, which it updates.
    // A walk starts with @p bound invalid; every pass that dispatches
    // material draw items calls this before each draw.
    ALPHA_API void
    bind_per_draw(gpu::render_pass_encoder& encoder, const draw_item& item, uint32_t slot, gpu::bind_group& bound);

    // Determinant of @p model's upper-left 3x3: negative when the
    // transform mirrors (an odd number of negative scale axes).
    ALPHA_API float model_determinant(const core::math::mat4& model);

    // Whether @p model flips handedness and so reverses triangle winding.
    ALPHA_API bool is_mirrored(const core::math::mat4& model);

    // The normal matrix of @p model, widened to a mat4 (see
    // @ref gpu_draw_data::normal): the inverse-transpose of the upper-left
    // 3x3; a singular 3x3 (a zero scale axis) falls back to the model's own
    // 3x3 so the record never carries NaNs.
    ALPHA_API core::math::mat4 normal_matrix(const core::math::mat4& model);

    // The material slot @p record carries (see @ref draw_data_flags).
    constexpr uint32_t draw_material_slot(const gpu_draw_data& record) noexcept
    {
        return record.flags >> draw_data_flags::material_shift;
    }

    // Sets the material slot @p record carries to @p slot, at most
    // @ref draw_data_flags::max_material_slot.
    ALPHA_API void set_draw_material_slot(gpu_draw_data& record, uint32_t slot);

    // The record of a rigid draw placed at @p model this frame and at
    // @p previous_model the frame before, with @p normal the normal matrix
    // of @p model (@ref normal_matrix), with material slot 0; flagged
    // @ref draw_data_flags::moved when the two placements differ.
    ALPHA_API gpu_draw_data make_draw_data(const core::math::mat4& model,
                                           const core::math::mat4& normal,
                                           const core::math::mat4& previous_model);

    // The layout of the draw-data group: the draw records at
    // @c shader_bindings::draws and the joint palettes at
    // @c shader_bindings::per_draw_joints, both read-only storage buffers.
    // Every 3D material template, the shadow pipelines and the velocity
    // pass's object pipelines build their slot-1 layout from it, so the one
    // group the renderer builds over the frame's buffers binds to all of
    // them.
    ALPHA_API gpu::bind_group_layout_descriptor draw_data_layout_descriptor();

    /**
     * @brief The layout of the group a lit material's mesh pipeline binds at
     *        slot 1 in place of the draw-data group: the draw records, and
     *        what its mesh stage draws the clusters the GPU culling kept
     *        from (gpu::shader_bindings::mesh_members and the bindings after
     *        it; include/lit_vertex.hlsli).
     */
    ALPHA_API gpu::bind_group_layout_descriptor mesh_draw_layout_descriptor();
} // namespace rendering_engine
