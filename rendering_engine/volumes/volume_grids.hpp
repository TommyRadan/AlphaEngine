// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file volume_grids.hpp
 * @brief The buffer of every drawn volume's grids, which the renderer
 *        keeps on the device for the volumetric fog pass to march.
 */

#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/volumes/packed_volumes.hpp>

namespace assets
{
    struct volume_asset;
} // namespace assets

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    } // namespace gpu

    struct render_world;

    /**
     * @brief The most bytes of grids the buffer holds: WebGPU's least
     *        storage binding size, which every backend allows.
     */
    inline constexpr std::size_t max_volume_grid_bytes = std::size_t{128} << 20u;

    /**
     * @brief The grids of the world's drawn volumes in one storage buffer
     *        (@ref plan_volume_grids), uploaded again only when the set of
     *        grids changes; the assets they come from are held while the
     *        buffer holds their grids.
     */
    struct volume_grid_buffer
    {
        explicit volume_grid_buffer(gpu::device& device);
        ~volume_grid_buffer();

        volume_grid_buffer(const volume_grid_buffer&) = delete;
        volume_grid_buffer& operator=(const volume_grid_buffer&) = delete;

        /** @brief Gathers @p world's drawn volumes and uploads their grids when they changed. */
        void update(const render_world& world);

        /** @brief The buffer, invalid while no volume is drawn. */
        gpu::buffer buffer() const noexcept
        {
            return m_buffer;
        }

        /** @brief Where each grid lies in @ref buffer. */
        const volume_grid_pack& pack() const noexcept
        {
            return m_pack;
        }

        /** @brief The world's drawn volumes, as the last @ref update gathered them. */
        const std::vector<const volume_proxy*>& drawn() const noexcept
        {
            return m_drawn;
        }

    private:
        gpu::device* m_device{nullptr};
        gpu::buffer m_buffer{};
        volume_grid_pack m_pack{};
        std::vector<const volume_proxy*> m_drawn;
        // The assets whose grids the buffer holds, so a grid's address in
        // the pack names the same grid until the next upload.
        std::vector<std::shared_ptr<const assets::volume_asset>> m_held;
        // Whether the last plan dropped grids, warned about once a change.
        bool m_warned{false};
    };
} // namespace rendering_engine
