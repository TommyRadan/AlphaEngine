// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file fluid_simulator.hpp
 * @brief The renderer's grid fluids on the GPU: each drawn fluid's
 *        textures and the compute kernels that step it
 *        (@c shaders/passes/fluid_simulation.hlsl), recorded on the
 *        frame's encoder before any view marches them.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/volumes/fluid.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct render_world;

    /** @brief The most steps a fluid runs in one frame; its owner's steps past it are dropped. */
    inline constexpr std::uint32_t max_fluid_steps_per_frame = 4;

    /** @brief A fluid the views march this frame: its proxy and the texture of its density and heat. */
    struct fluid_frame_entry
    {
        const fluid_proxy* proxy{nullptr};
        /** @brief rgba16f, x density and y heat (kelvin over the ambient) at each cell's centre. */
        gpu::texture scalars{};
    };

    /**
     * @brief Steps the world's drawn fluids on the GPU.
     *
     * Each fluid gets its textures the first frame it is drawn, at its
     * resolution (again when that changes), and lets go of them the first
     * frame it is not: two of the velocity on the faces and two of the
     * density and heat, between which the kernels ping-pong, the curl, the
     * divergence and two of the pressure, the last kept from step to step
     * as the next solve's start. A step records the nine kernels' dispatches
     * as fluid_simulation.hpp orders them, each a compute pass of its own.
     * A device without compute runs no fluid, and draws none.
     */
    class fluid_simulator
    {
    public:
        explicit fluid_simulator(gpu::device& device);
        ~fluid_simulator();

        fluid_simulator(const fluid_simulator&) = delete;
        fluid_simulator& operator=(const fluid_simulator&) = delete;

        /** @brief Whether the device runs the kernels. */
        bool supported() const noexcept
        {
            return m_supported;
        }

        /** @brief Gathers @p world's drawn fluids and records each one's steps on @p encoder. */
        void update(const render_world& world, gpu::command_encoder& encoder);

        /** @brief The fluids the last update stepped, with their textures. */
        const std::vector<fluid_frame_entry>& frame() const noexcept
        {
            return m_frame;
        }

    private:
        struct instance;

        // The kernels, in fluid_simulation.hlsl's order.
        static constexpr std::size_t kernel_count = 9;

        void make_instance(instance& state, const std::array<std::uint32_t, 3>& resolution);
        void release_instance(instance& state);
        void dispatch(gpu::command_encoder& encoder,
                      std::size_t kernel,
                      gpu::bind_group group,
                      uint32_t offset,
                      const std::array<std::uint32_t, 3>& resolution);

        gpu::device* m_device{nullptr};
        bool m_supported{false};
        std::array<gpu::shader_module, kernel_count> m_shaders{};
        std::array<gpu::bind_group_layout, kernel_count> m_layouts{};
        std::array<gpu::pipeline, kernel_count> m_pipelines{};
        std::vector<std::unique_ptr<instance>> m_instances;
        std::vector<const fluid_proxy*> m_drawn;
        std::vector<fluid_frame_entry> m_frame;
    };
} // namespace rendering_engine
