// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gpu_culling.hpp
 * @brief The GPU half of a pass's culling: tests a cull plan's draws on the
 *        GPU and issues each batch's survivors as one draw-count indirect
 *        call.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/cull_plan.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
        struct render_pass_encoder;
    } // namespace gpu

    class depth_pyramid;

    /**
     * @brief Views one cull plan can test against: as many as the local
     *        shadow pass renders atlas tiles at most
     *        (@c max_local_shadow_tiles): 8 spot tiles, 4 x 6 point tiles and
     *        2 x 6 area light tiles. The views block (@ref gpu_cull_views,
     *        9,312 bytes at 48) is a uniform buffer every backend binds from
     *        the upload ring at a dynamic offset, inside Vulkan's guaranteed
     *        16 KiB uniform range and Direct3D 12's 64 KiB constant buffer
     *        view.
     */
    constexpr uint32_t max_cull_views = 48;

    /**
     * @brief Which test a culling dispatch runs (see @ref gpu_culling).
     *
     * @c single keeps every draw in its view's frustum. A two-phase view
     * keeps, in @c first, the draws in the frustum that were visible the
     * frame before, and in @c second those in the frustum that were not and
     * that the depth pyramid built from the first phase's depth does not
     * hide, recording who is visible for the next frame.
     */
    enum class cull_phase : uint32_t
    {
        single = 0,
        first = 1,
        second = 2,
    };

    /**
     * @brief How a view tests a cluster's backface cone, in the w of
     *        @ref gpu_cull_view::eye.
     */
    enum class cull_cone_test : uint32_t
    {
        // No cone test (a shadow view, whose casters may draw either face).
        none = 0,
        // From an eye at a point (a perspective view).
        point = 1,
        // Along a direction (an orthographic view).
        direction = 2,
    };

    /**
     * @brief One view's eye for the clusters' cone test: the eye's position
     *        or the view's direction, and how to test.
     */
    struct cull_eye
    {
        core::math::vec3 position{};
        cull_cone_test test{cull_cone_test::none};
        // The pixels a world-space length covers on screen, per unit of
        // distance from @ref position for a perspective view (half the
        // viewport's height times the projection's vertical scale), or,
        // negated, at any distance for an orthographic one; and the most
        // pixels a cluster's level-of-detail error may cover. A cluster of a
        // hierarchy is drawn where its own error projects within that and
        // its parent's does not. A scale of 0 draws the finest level. A
        // shadow view picks the levels the main view draws: its eye is the
        // main camera's, with no cone test.
        float lod_scale{0.0f};
        float lod_threshold{0.0f};
    };

    /**
     * @brief The eye of a camera placed by @p world with @p projection, for a
     *        view @p viewport_height pixels high: with @p cone_test, the
     *        camera's position (perspective) or forward direction
     *        (orthographic) for the clusters' cone test, else its position
     *        and no cone test (a shadow view, which draws the main view's
     *        levels); and the clusters' levels picked by @p lod_threshold
     *        pixels.
     */
    ALPHA_API cull_eye camera_cull_eye(const core::math::mat4& world,
                                       const core::math::mat4& projection,
                                       uint32_t viewport_height,
                                       float lod_threshold,
                                       bool cone_test);

    /** @brief One view, in the std140 layout of @c CullView (include/gpu_cull.hlsli). */
    struct gpu_cull_view
    {
        core::math::mat4 view_projection{};
        std::array<core::math::vec4, 6> planes{};
        std::array<uint32_t, 4> flags{};
        core::math::vec4 eye{};
    };

    static_assert(sizeof(gpu_cull_view) == 192, "a cull view is a mat4, six vec4s, a uvec4 and a vec4");

    /** @brief The views block, in the std140 layout of @c CullViews. */
    struct gpu_cull_views
    {
        std::array<gpu_cull_view, max_cull_views> views{};
        std::array<uint32_t, 4> counts{};
        std::array<uint32_t, 4> pyramid{};
        core::math::mat4 previous_view_projection{};
    };

    static_assert(sizeof(gpu_cull_views) == 192 * max_cull_views + 96, "the views block has no padding");

    /**
     * @brief Culls one pass's cull plan on the GPU and draws what survives.
     *
     * Each frame the pass plans its draws (@ref cull_plan), hands the plan
     * and its views' view-projections to @ref upload in its prepare, records
     * one or two culling dispatches in its record (@ref cull) and, inside
     * its render pass, issues each batch with @ref draw: one
     * @c draw_indexed_indirect_count over the batch's records, its draw
     * count read from the buffer the dispatch wrote. A dispatch tests every
     * member against its view (shaders/passes/gpu_cull.hlsl), then the
     * clusters of every member that has them (gpu_cull_clusters.hlsl:
     * frustum, backface cone and depth pyramid), each cluster a record slot
     * of its own, then gathers each batch's kept slots, in order, into the
     * batch's records (gpu_cull_compact.hlsl); a draw names its record by
     * its first instance. The records and counts come in two sets, so a two-phase
     * pass draws its first phase from one while the second phase's dispatch
     * writes the other.
     *
     * The culling keeps one visibility word per draw
     * record (the resident draw records' slots, @ref set_history_slots)
     * across frames, for two-phase occlusion culling; it starts at zero, so
     * a draw first seen is drawn in the second phase. A first phase tests
     * the clusters of the draws it keeps against the previous frame's depth
     * pyramid, through that frame's view-projection, when the pyramid it is
     * handed was built the frame before; the second phase draws the clusters
     * that test missed and this frame's pyramid does not hide.
     *
     * @ref supported is false on a device without compute or indirect draws:
     * the pass then draws directly, as it would without GPU culling.
     *
     * Occlusion is tested in the camera view's depth, reversed
     * (view_depth.hpp); a shadow view is not tested for occlusion.
     */
    class gpu_culling
    {
    public:
        gpu_culling(gpu::device& device, const char* name);
        ~gpu_culling();

        gpu_culling(const gpu_culling&) = delete;
        gpu_culling& operator=(const gpu_culling&) = delete;
        gpu_culling(gpu_culling&&) = delete;
        gpu_culling& operator=(gpu_culling&&) = delete;

        /** @brief Whether the device can cull on the GPU and draw indirect. */
        bool supported() const noexcept
        {
            return m_cull_pipeline.valid() && m_compact_pipeline.valid() && m_clusters_pipeline.valid();
        }

        /**
         * @brief Names the render origin this frame's views are relative to
         *        (frame_context::render_origin): the view-projection kept
         *        from the frame before, which the first phase tests the
         *        previous pyramid through, moves into this frame's render
         *        space when the origin moved.
         */
        void set_render_origin(const core::math::dvec3& origin);

        /** @brief Makes room for history words of draw records [0, @p slots). */
        void set_history_slots(std::size_t slots);

        /**
         * @brief Uploads @p plan's members and batches for this frame, with
         *        @p view_projections, one per view the plan's batches name,
         *        and @p eyes, the views' eyes for the clusters' cone test
         *        (none for a view past its end). Main thread, inside the
         *        device's frame.
         */
        void upload(const cull_plan& plan,
                    std::span<const core::math::mat4> view_projections,
                    std::span<const cull_eye> eyes = {});

        /**
         * @brief The buffer the plan's clusters are read from (the mesh
         *        arena's, @ref mesh_arena::cluster_buffer), or an invalid
         *        handle for a plan without clusters. Set before @ref cull.
         */
        void set_cluster_buffer(gpu::buffer clusters);

        /**
         * @brief Records the culling of this frame's plan in @p phase into
         *        record set @p record_set (0 or 1), testing the second
         *        phase against @p pyramid when it is given, and the first
         *        phase's clusters against it when it holds the previous
         *        frame's pyramid.
         */
        void cull(gpu::command_encoder& encoder, cull_phase phase, uint32_t record_set, const depth_pyramid* pyramid);

        /**
         * @brief Issues batch @p batch's kept draws from record set
         *        @p record_set. The caller has bound the batch's pipeline,
         *        groups and buffers and pushed a draw index of 0.
         */
        void draw(gpu::render_pass_encoder& encoder, uint32_t batch, uint32_t record_set) const;

        /**
         * @brief Issues batch @p batch's kept clusters from record set
         *        @p record_set through a mesh pipeline: one mesh-task launch
         *        of a workgroup per cluster, its size read from the launch
         *        the compaction wrote. The caller has bound the batch's mesh
         *        pipeline, its groups (slot 1 over @ref mesh_buffers) and
         *        pushed the batch's index.
         */
        void draw_meshes(gpu::render_pass_encoder& encoder, uint32_t batch, uint32_t record_set) const;

        /** @brief What a mesh stage reads the kept clusters of record set @p record_set from. */
        struct mesh_inputs
        {
            gpu::buffer members{};
            gpu::buffer batches{};
            gpu::buffer tasks{};
            gpu::buffer launches{};
            gpu::buffer clusters{};
        };

        /** @brief This frame's @ref mesh_inputs of record set @p record_set. */
        mesh_inputs mesh_buffers(uint32_t record_set) const;

        /** @brief Number of members this frame. */
        uint32_t member_count() const noexcept
        {
            return m_member_count;
        }

        /**
         * @brief How many record slots the culling dropped in the newest
         *        frame whose results are back on the CPU: a slot per member
         *        without clusters and per cluster of a member with them, less
         *        the records its compaction counted (both phases' together),
         *        read @ref upload's frame slot ago. 0 before any frame is back.
         */
        uint32_t last_culled() const noexcept
        {
            return m_last_culled;
        }

        /**
         * @brief How many triangles the records the culling kept drew in the
         *        same frame as @ref last_culled.
         */
        uint64_t last_triangles() const noexcept
        {
            return m_last_triangles;
        }

    private:
        // Grows @p buffer to hold @p bytes; true when it was reallocated.
        bool ensure(gpu::buffer& buffer, std::size_t& capacity, std::size_t bytes, uint32_t usage, const char* label);
        void rebuild_groups(gpu::texture pyramid, gpu::buffer clusters);

        gpu::device* m_device;
        const char* m_name;

        gpu::shader_module m_cull_shader{};
        gpu::shader_module m_compact_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_cull_pipeline{};
        gpu::pipeline m_compact_pipeline{};
        gpu::shader_module m_clusters_shader{};
        gpu::pipeline m_clusters_pipeline{};
        // A cluster bound when the plan names no cluster buffer.
        gpu::buffer m_empty_clusters{};
        gpu::buffer m_cluster_buffer{};
        gpu::buffer m_group_clusters{};
        // The pyramid the last second phase tested, the view-projection of
        // that frame, and whether that was the frame before this one.
        gpu::texture m_previous_pyramid{};
        core::math::mat4 m_previous_view_projection{};
        // The render origin m_previous_view_projection is relative to.
        core::math::dvec3 m_previous_origin{};
        bool m_pyramid_built_this_frame{false};
        bool m_previous_pyramid_valid{false};
        // A 1x1 pyramid bound when the dispatch tests none.
        gpu::texture m_empty_pyramid{};

        gpu::buffer m_members{};
        std::size_t m_members_capacity{0};
        gpu::buffer m_batches{};
        std::size_t m_batches_capacity{0};
        gpu::buffer m_verdicts{};
        std::size_t m_verdicts_capacity{0};
        std::array<gpu::buffer, 2> m_records{};
        std::array<std::size_t, 2> m_records_capacity{};
        std::array<gpu::buffer, 2> m_counts{};
        std::array<std::size_t, 2> m_counts_capacity{};
        // Per record set, each kept slot as a mesh task (its member and
        // cluster), and each batch's mesh-task launch.
        std::array<gpu::buffer, 2> m_tasks{};
        std::array<std::size_t, 2> m_tasks_capacity{};
        std::array<gpu::buffer, 2> m_launches{};
        std::array<std::size_t, 2> m_launches_capacity{};
        gpu::buffer m_history{};
        std::size_t m_history_capacity{0};

        // One group per record set, over the buffers above and the pyramid
        // texture they were built with.
        std::array<gpu::bind_group, 2> m_groups{};
        gpu::texture m_group_pyramid{};
        bool m_groups_stale{true};

        // One buffer per frame slot that each frame's counts are copied
        // into, the capacity of each (in words per record set: a batch's
        // record count and its triangle count), and what the frame that
        // last used the slot copied: its record slot count and the batch
        // count of each set, which @ref upload reads back once the slot
        // comes round again.
        struct readback_slot
        {
            gpu::buffer buffer{};
            std::size_t capacity{0};
            uint32_t slots{0};
            std::array<uint32_t, 2> counts{};
        };
        std::vector<readback_slot> m_readback;
        uint32_t m_last_culled{0};
        uint64_t m_last_triangles{0};
        std::vector<uint32_t> m_readback_scratch;

        // This frame's views (their flags set per dispatch), member count
        // and batches, whose first records and sizes the draws read.
        gpu_cull_views m_views{};
        uint32_t m_member_count{0};
        uint32_t m_slot_count{0};
        std::vector<gpu_cull_batch> m_frame_batches;
        // Records at their slots, each slot's draw index pushed (a device that honours no first instance,
        // gpu::device_features::indirect_first_instance), and the draw index of each slot.
        bool m_fixed_slots{false};
        std::vector<uint32_t> m_slot_draw_index;
    };
} // namespace rendering_engine
