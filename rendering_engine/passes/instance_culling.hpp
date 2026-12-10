// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file instance_culling.hpp
 * @brief Culls the instances of a pass's instanced draws on the GPU, one by
 *        one, against the view frustum and past a distance of the camera.
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct draw_item;

    /** @brief One instanced draw's parameters, in the std140 layout of @c Params (instance_cull.hlsl). */
    struct gpu_instance_cull_params
    {
        std::array<core::math::vec4, 6> planes{};
        core::math::vec4 bounds_min{};
        core::math::vec4 bounds_max{};
        // xyz the camera's world position, w the distance past which an
        // instance is culled, 0 for none.
        core::math::vec4 camera{};
        std::array<uint32_t, 4> counts{};
        // x the vec4s of an instance record, y the vec4 of a record its own
        // box starts at, 0 for @ref bounds_min and @ref bounds_max.
        std::array<uint32_t, 4> layout{};
    };

    static_assert(sizeof(gpu_instance_cull_params) == 176, "the parameters are nine vec4s and two uvec4s");

    /**
     * @brief The layout word of @ref gpu_instance_cull_params for instance
     *        records of @p stride bytes: a mesh_instance's, tested by the
     *        geometry's bounds, or a GPU-animated instance's, tested by the
     *        box its record carries (animated_instances.hpp); none for any
     *        other stride, which the culling cannot read.
     */
    std::optional<std::array<uint32_t, 4>> instance_cull_layout(uint32_t stride) noexcept;

    /**
     * @brief Culls each instance of a pass's instanced draws against its
     *        view on the GPU, so an instanced draw issues only the instances
     *        the view can see.
     *
     * An instanced draw (an instanced_mesh) is one proxy, culled whole by
     * its box on the CPU however many instances it holds. In its prepare the
     * pass hands each instanced draw it keeps to @ref add, with the bounds of
     * its geometry and the distance past which it draws none of them; the
     * culling points the pass's copy of the draw at a stream and an
     * indexed-indirect record of its own, and @ref cull, which the pass
     * records before the render pass that draws them, fills them: one
     * workgroup per draw tests every instance's box against the view's
     * frustum and its distance from the camera and writes the survivors, in
     * their original order, and their count
     * (shaders/passes/instance_cull.hlsl). The draw then issues the same
     * instances, in the same order, less the ones outside the view or too
     * far. Each frame's kept counts are copied back to the CPU, where a
     * later frame reads them (@ref last_kept).
     *
     * The streams are kept per draw record (a proxy slot) and freed once a
     * draw has gone unused for a while; a pass keeps one culling per view.
     * @ref supported is false on a device without compute or indirect
     * draws, and @ref add then leaves every draw as it is.
     */
    class instance_culling
    {
    public:
        explicit instance_culling(gpu::device& device);
        ~instance_culling();

        instance_culling(const instance_culling&) = delete;
        instance_culling& operator=(const instance_culling&) = delete;
        instance_culling(instance_culling&&) = delete;
        instance_culling& operator=(instance_culling&&) = delete;

        /** @brief Whether the device can cull on the GPU and draw indirect. */
        bool supported() const noexcept
        {
            return m_pipeline.valid();
        }

        /**
         * @brief Starts a frame's culling against @p view_projection's
         *        frustum, its distances measured from @p camera, a world
         *        position; reads back the counts of the last frame that used
         *        this frame's slot.
         */
        void begin(const core::math::mat4& view_projection, const core::math::vec3& camera);

        /**
         * @brief Culls @p item, an instanced indexed-indirect draw whose
         *        geometry has object-space bounds @p bounds, dropping its
         *        instances whose boxes lie past @p max_distance metres from
         *        the camera as well (0 for none): points its instance
         *        stream and indirect record at the culled ones. False,
         *        leaving it as it is, for a draw it cannot cull. Main
         *        thread, inside the device's frame.
         */
        bool add(draw_item& item, const core::math::aabb& bounds, float max_distance = 0.0f);

        /** @brief Records the culling of every draw @ref add took this frame. */
        void cull(gpu::command_encoder& encoder);

        /** @brief Draws @ref add took this frame. */
        uint32_t draw_count() const noexcept
        {
            return m_frame_draws;
        }

        /**
         * @brief The instances the culling tested and those it kept, in the
         *        newest frame whose counts are back on the CPU (a few frames
         *        behind); 0 before any is.
         */
        uint32_t last_tested() const noexcept
        {
            return m_last_tested;
        }
        uint32_t last_kept() const noexcept
        {
            return m_last_kept;
        }

        /** @brief Of @ref last_tested and @ref last_kept, the GPU-animated instances. */
        uint32_t last_animated_tested() const noexcept
        {
            return m_last_animated_tested;
        }
        uint32_t last_animated_kept() const noexcept
        {
            return m_last_animated_kept;
        }

    private:
        // What one draw record's culling keeps across frames: the kept
        // stream and the indirect record it writes, the group over them,
        // the source stream and upload buffer the group was built over, and
        // this frame's parameters.
        struct entry
        {
            gpu::buffer kept{};
            uint32_t capacity{0};
            // The bytes of a record the kept stream was made for.
            uint32_t stride{0};
            gpu::buffer args{};
            gpu::bind_group group{};
            gpu::buffer group_source{};
            gpu::buffer group_upload{};
            uint32_t params_offset{0};
            uint64_t last_frame{0};
        };

        void release(entry& draw);

        // A frame slot's copy of the indirect records its frame wrote,
        // which @ref begin reads once the slot comes round again, and the
        // instances its draws tested.
        struct readback_slot
        {
            gpu::buffer buffer{};
            uint32_t capacity{0};
            uint32_t draws{0};
            uint32_t tested{0};
            // Which of its draws were GPU-animated, and their instances.
            std::vector<uint8_t> animated;
            uint32_t animated_tested{0};
        };

        gpu::device* m_device;
        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};

        std::array<core::math::vec4, 6> m_planes{};
        core::math::vec3 m_camera{};
        // Instances add took this frame.
        uint32_t m_frame_tested{0};
        std::vector<readback_slot> m_readback;
        std::vector<uint32_t> m_readback_scratch;
        uint32_t m_last_tested{0};
        uint32_t m_last_kept{0};
        uint32_t m_last_animated_tested{0};
        uint32_t m_last_animated_kept{0};
        std::unordered_map<uint32_t, entry> m_entries;
        // The draw records add took this frame, in order.
        std::vector<uint32_t> m_frame_records;
        // Whether each of them is GPU-animated, and the animated instances.
        std::vector<uint8_t> m_frame_animated;
        uint32_t m_frame_animated_tested{0};
        uint32_t m_frame_draws{0};
        uint64_t m_frame{0};
    };
} // namespace rendering_engine
