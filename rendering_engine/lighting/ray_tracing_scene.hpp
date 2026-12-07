// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ray_tracing_scene.hpp
 * @brief The scene as rays see it: a bottom-level acceleration structure per
 *        mesh geometry the world places, and a top-level structure over
 *        every placed mesh that casts a shadow, built on the GPU each frame
 *        ray-traced effects run (gpu/acceleration_structure.hpp).
 *
 * Which proxies a ray sees (@ref ray_traceable) and when a geometry's
 * structure goes (@ref ray_tracing_geometry_stale) run without a device and
 * are unit-tested.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <rendering_engine/gpu/acceleration_structure.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine
{
    struct render_world;
    struct mesh_proxy;
    struct mesh_asset;

    /**
     * @brief Whether a ray sees @p proxy: a visible, placed, uninstanced
     *        scene mesh that casts a shadow, drawn from indexed triangle
     *        geometry whose records start with a position, neither skinned
     *        nor morphed (their vertex streams move on the GPU, which the
     *        structure built from the bind pose would not follow).
     */
    bool ray_traceable(const mesh_proxy& proxy);

    /** @brief The frames a geometry's structure is kept after the last frame a ray saw it. */
    constexpr uint64_t ray_tracing_geometry_lifetime = 120;

    /**
     * @brief Whether a geometry's structure last used in frame @p last_used
     *        is released in frame @p frame.
     */
    constexpr bool ray_tracing_geometry_stale(uint64_t last_used, uint64_t frame) noexcept
    {
        return frame > last_used && frame - last_used > ray_tracing_geometry_lifetime;
    }

    /** @brief The fewest instances a top-level structure is made for. */
    constexpr uint32_t ray_tracing_min_instance_capacity = 64;

    /**
     * @brief The instance capacity a top-level structure is made with for
     *        @p instances instances: the next power of two, at least
     *        @ref ray_tracing_min_instance_capacity, so a scene that grows a
     *        little does not make a new structure every frame.
     */
    uint32_t ray_tracing_instance_capacity(uint32_t instances) noexcept;

    /**
     * @brief The acceleration structures of a render world, owned by the
     *        renderer while a ray-traced effect runs.
     *
     * @ref update collects the world's @ref ray_traceable proxies, builds a
     * bottom-level structure for each geometry the first frame a ray sees it
     * (kept, with the geometry, until @ref ray_tracing_geometry_stale), and
     * builds the top-level structure over the proxies' placements, all at
     * the head of the frame's encoder, before any view's passes trace it.
     */
    class ray_tracing_scene
    {
    public:
        explicit ray_tracing_scene(gpu::device& device);
        ~ray_tracing_scene();

        ray_tracing_scene(const ray_tracing_scene&) = delete;
        ray_tracing_scene& operator=(const ray_tracing_scene&) = delete;

        /** @brief Records this frame's builds of @p world's structures on @p encoder. */
        void update(const render_world& world, gpu::command_encoder& encoder, uint64_t frame_index);

        /** @brief The top-level structure the last @ref update built, invalid before the first. */
        gpu::acceleration_structure top_level() const noexcept
        {
            return m_built ? m_top_level : gpu::acceleration_structure{};
        }

        /** @brief The instances the last @ref update put in the top-level structure. */
        uint32_t instance_count() const noexcept
        {
            return m_instance_count;
        }

        /** @brief The geometries with a bottom-level structure. */
        size_t geometry_count() const noexcept
        {
            return m_geometries.size();
        }

    private:
        struct geometry
        {
            // Kept alive while its structure is: the structure was built from
            // its buffers.
            std::shared_ptr<const mesh_asset> mesh;
            gpu::acceleration_structure structure{};
            uint64_t last_used{0};
        };

        gpu::acceleration_structure bottom_level(const std::shared_ptr<const mesh_asset>& mesh,
                                                 gpu::command_encoder& encoder,
                                                 uint64_t frame_index);

        gpu::device* m_device{nullptr};
        std::unordered_map<const mesh_asset*, geometry> m_geometries;
        std::vector<gpu::acceleration_structure_instance> m_instances;
        gpu::acceleration_structure m_top_level{};
        uint32_t m_capacity{0};
        uint32_t m_instance_count{0};
        bool m_built{false};
    };
} // namespace rendering_engine
