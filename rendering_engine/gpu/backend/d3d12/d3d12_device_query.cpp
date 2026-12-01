// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_query.cpp
 * @brief @c d3d12_device's query sets. The device reports no timestamp
 *        queries (@c device_features::timestamp_queries), so a set is a
 *        record that resolves nothing.
 */

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    query_set d3d12_device::create_query_set(const query_set_descriptor& descriptor)
    {
        d3d12_query_set record{};
        record.count = descriptor.count;
        return query_set{m_query_sets.insert(record)};
    }

    void d3d12_device::destroy(query_set handle)
    {
        m_query_sets.remove(handle.id);
    }

    bool
    d3d12_device::resolve_queries(query_set /*set*/, uint32_t /*first*/, uint32_t /*count*/, uint64_t* /*out_ticks*/)
    {
        return false;
    }
} // namespace rendering_engine::gpu::backend::d3d12
