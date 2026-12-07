// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file null_factory.cpp
 * @brief The factory entry point for the null backend, which
 *        @ref rendering_engine::gpu::create_device calls for
 *        @c backend_type::null.
 */

#include <memory>

#include <rendering_engine/gpu/backend/null/null_device.hpp>

namespace rendering_engine::gpu::backend::null
{
    std::unique_ptr<device> make_null_device()
    {
        // A headless engine runs no shader, so its device asks for no code.
        auto device = std::make_unique<null_device>();
        device->set_compiles_shaders(false);
        return device;
    }
} // namespace rendering_engine::gpu::backend::null
