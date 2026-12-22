// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file global_distance_field_volume.hpp
 * @brief The global distance field on the GPU: the clipmap's textures and
 *        the kernel that composes their chunks from the placed meshes'
 *        fields.
 *
 * Owned by the renderer while @c graphics_settings::distance_fields is on,
 * on a device with compute. Each level is a 3D @c r32_float texture of
 * @ref global_distance_field_resolution cells a side, a storage texture the
 * kernel (@c shaders/passes/global_distance_field.hlsl) writes and the
 * passes that read the field load texel by texel, filtering themselves, so
 * the format needs neither filtering nor read-write storage (as WebGPU's
 * core formats have it). Each frame, before any view records,
 * @ref global_distance_field_volume::update gathers the world's placed,
 * rigid mesh proxies whose meshes have fields (skinned, morphed and
 * instanced draws add nothing), places their fields in the atlas
 * (lighting/distance_field_atlas.hpp), lets the plan
 * (lighting/global_distance_field.hpp) pick the chunks to compose around
 * the camera and dispatches the kernel once per level that has any: two
 * workgroups of 8x8x4 threads per chunk (WebGPU's default limits allow 256
 * threads a workgroup), each cell the least distance of the chunk's
 * instances' fields at its centre, clamped to the level's reach.
 * The renderer publishes @ref global_distance_field_volume::data to every
 * view as @c frame_resources::global_distance_field.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/distance_field_atlas.hpp>
#include <rendering_engine/lighting/global_distance_field.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct render_world;

    /**
     * @brief The global distance field as the passes that read it see it:
     *        each level's texture, the world point its window starts at and
     *        its cell, and which levels hold their current distances.
     */
    struct global_distance_field_data
    {
        std::array<gpu::texture, global_distance_field_levels> levels{};
        /**
         * @brief Each level's instance texture (@c r32_uint, the levels'
         *        layout): per cell, the handle index plus one of the proxy
         *        whose surface is nearest its centre, 0 where none is within
         *        the level's reach.
         */
        std::array<gpu::texture, global_distance_field_levels> instances{};
        /** @brief Per level: the window's first corner in xyz and the level's cell in w. */
        std::array<std::array<float, 4>, global_distance_field_levels> windows{};
        /** @brief Bit @c l set while level @c l has no chunk left to compose. */
        uint32_t ready{0};
    };

    /** @brief Floats of the block the readers take the field's levels in: two vec4 per level. */
    inline constexpr std::size_t global_distance_field_param_floats = 8 * global_distance_field_levels;

    /**
     * @brief The block @c shaders/include/global_distance_field.hlsli reads:
     *        per level, its window's first corner and its cell, then its
     *        reach and whether it is ready.
     */
    ALPHA_API std::array<float, global_distance_field_param_floats>
    pack_global_distance_field_params(const global_distance_field_data& data) noexcept;

    /** @brief The global distance field on the GPU; see the file comment. */
    class ALPHA_API global_distance_field_volume
    {
    public:
        /** @brief A field on @p device whose atlas holds @p brick_capacity bricks. */
        global_distance_field_volume(gpu::device& device, uint32_t brick_capacity);
        ~global_distance_field_volume();

        global_distance_field_volume(const global_distance_field_volume&) = delete;
        global_distance_field_volume& operator=(const global_distance_field_volume&) = delete;

        /** @brief Whether the device runs the kernel and the textures and buffers were made. */
        bool supported() const noexcept
        {
            return m_supported;
        }

        /**
         * @brief Composes this frame's chunks around @p camera (in render
         *        space) from @p world's mesh proxies, on @p encoder.
         */
        void update(const render_world& world, const core::math::vec3& camera, gpu::command_encoder& encoder);

        /** @brief The field as the passes read it. */
        const global_distance_field_data& data() const noexcept
        {
            return m_data;
        }

        const distance_field_atlas& atlas() const noexcept
        {
            return *m_atlas;
        }

        const global_distance_field_plan& plan() const noexcept
        {
            return m_plan;
        }

        /** @brief The instances the last update composed from. */
        uint32_t instance_count() const noexcept
        {
            return static_cast<uint32_t>(m_planned.size());
        }

        /** @brief The bytes of the clipmap's textures and the atlas's buffers. */
        std::size_t memory_bytes() const noexcept;

    private:
        void release_groups();
        bool reserve(gpu::buffer& buffer, std::size_t& capacity, std::size_t size, const char* name);

        gpu::device* m_device{nullptr};
        std::unique_ptr<distance_field_atlas> m_atlas;
        global_distance_field_plan m_plan;
        global_distance_field_data m_data{};
        bool m_supported{false};

        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};

        // The frame's instances, the picked chunks and their instance
        // lists, grown as they need.
        std::vector<gpu_distance_field_instance> m_instances;
        std::vector<distance_field_instance> m_planned;
        gpu::buffer m_instance_buffer{};
        std::size_t m_instance_capacity{0};
        gpu::buffer m_list_buffer{};
        std::size_t m_list_capacity{0};
        gpu::buffer m_chunk_buffer{};
        std::size_t m_chunk_capacity{0};

        // One group per level over the buffers above, rebuilt when one of
        // them is made again.
        std::array<gpu::bind_group, global_distance_field_levels> m_groups{};
    };
} // namespace rendering_engine
