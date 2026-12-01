// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file instance_culling.hpp
 * @brief Culls the instances of a pass's instanced draws on the GPU, one by
 *        one, against the view frustum.
 */

#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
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

    /** @brief One instanced draw's parameters, in the std140 layout of @c Params (instance_cull.comp.glsl). */
    struct gpu_instance_cull_params
    {
        std::array<core::math::vec4, 6> planes{};
        core::math::vec4 bounds_min{};
        core::math::vec4 bounds_max{};
        std::array<uint32_t, 4> counts{};
    };

    static_assert(sizeof(gpu_instance_cull_params) == 144, "the parameters are eight vec4s and a uvec4");

    /**
     * @brief Culls each instance of a pass's instanced draws against its
     *        view on the GPU, so an instanced draw issues only the instances
     *        the view can see.
     *
     * An instanced draw (an instanced_mesh) is one proxy, culled whole by
     * its box on the CPU however many instances it holds. In its prepare the
     * pass hands each instanced draw it keeps to @ref add, with the bounds of
     * its geometry; the culling points the pass's copy of the draw at a
     * stream and an indexed-indirect record of its own, and @ref cull, which
     * the pass records before the render pass that draws them, fills them:
     * one workgroup per draw tests every instance's box against the view's
     * frustum and writes the survivors, in their original order, and their
     * count (shaders/passes/instance_cull.comp.glsl). The draw then issues
     * the same instances, in the same order, less the ones outside the view.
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

        /** @brief Starts a frame's culling against @p view_projection's frustum. */
        void begin(const core::math::mat4& view_projection);

        /**
         * @brief Culls @p item, an instanced indexed-indirect draw whose
         *        geometry has object-space bounds @p bounds: points its
         *        instance stream and indirect record at the culled ones.
         *        False, leaving it as it is, for a draw it cannot cull.
         *        Main thread, inside the device's frame.
         */
        bool add(draw_item& item, const core::math::aabb& bounds);

        /** @brief Records the culling of every draw @ref add took this frame. */
        void cull(gpu::command_encoder& encoder);

        /** @brief Draws @ref add took this frame. */
        uint32_t draw_count() const noexcept
        {
            return m_frame_draws;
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
            gpu::buffer args{};
            gpu::bind_group group{};
            gpu::buffer group_source{};
            gpu::buffer group_upload{};
            uint32_t params_offset{0};
            uint64_t last_frame{0};
        };

        void release(entry& draw);

        gpu::device* m_device;
        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};

        std::array<core::math::vec4, 6> m_planes{};
        std::unordered_map<uint32_t, entry> m_entries;
        // The draw records add took this frame, in order.
        std::vector<uint32_t> m_frame_records;
        uint32_t m_frame_draws{0};
        uint64_t m_frame{0};
    };
} // namespace rendering_engine
