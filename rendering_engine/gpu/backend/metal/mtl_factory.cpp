// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_factory.cpp
 * @brief Metal backend entry point. The shared
 *        @ref rendering_engine::gpu::create_device dispatch in
 *        @c rendering_engine/gpu/factory.cpp calls into here for
 *        @c backend_type::metal.
 */

#include <memory>

#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine::gpu::backend::metal
{
    std::unique_ptr<device> make_mtl_device()
    {
        return std::make_unique<mtl_device>();
    }
} // namespace rendering_engine::gpu::backend::metal
