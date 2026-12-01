// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_factory.cpp
 * @brief The Direct3D 12 backend's entry point for
 *        @ref rendering_engine::gpu::create_device with
 *        @c backend_type::d3d12.
 */

#include <memory>

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    std::unique_ptr<device> make_d3d12_device(const device_options& options)
    {
        return std::make_unique<d3d12_device>(options);
    }
} // namespace rendering_engine::gpu::backend::d3d12
