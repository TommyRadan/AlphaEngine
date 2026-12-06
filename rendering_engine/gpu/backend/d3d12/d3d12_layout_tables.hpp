// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_layout_tables.hpp
 * @brief Where the Direct3D 12 backend puts each entry of a bind group
 *        layout: its descriptor tables and root parameters.
 *
 * A group's CBV/SRV/UAV entries share one descriptor table, its texture
 * slots' samplers one sampler table, and a dynamic uniform buffer is a
 * root CBV (d3d12_device_pipeline.cpp builds the root signature from it).
 * The assignment runs without a device and is unit-tested on every
 * platform.
 */

#pragma once

#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/bind_group.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    /**
     * @brief Where a layout entry lives in its group's tables: a slot of
     *        the CBV/SRV/UAV table (two for a storage buffer, its SRV then
     *        its UAV), a slot of the sampler table, or a root CBV.
     */
    struct d3d12_layout_slot
    {
        bind_group_layout_entry entry{};
        uint32_t table_slot{UINT32_MAX};
        uint32_t sampler_slot{UINT32_MAX};
        bool root_cbv{false};
    };

    /** @brief A bind group layout's tables: its slots, in the layout's order, and each table's size. */
    struct d3d12_layout_tables
    {
        std::vector<d3d12_layout_slot> slots;
        uint32_t table_size{0};
        uint32_t sampler_table_size{0};
        uint32_t dynamic_count{0};
    };

    /**
     * @brief The tables of @p descriptor. A @c sampler entry takes no slot:
     *        it names the sampler of the texture slot at its binding. A
     *        texture slot without its own sampler takes a slot of the
     *        CBV/SRV/UAV table alone.
     */
    d3d12_layout_tables make_layout_tables(const bind_group_layout_descriptor& descriptor);
} // namespace rendering_engine::gpu::backend::d3d12
