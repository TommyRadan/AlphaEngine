// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <memory>

#include <rendering_engine/gpu/backend/webgpu/wgpu_device.hpp>

namespace rendering_engine::gpu::backend::webgpu
{
    std::unique_ptr<device> make_wgpu_device(const device_options& options)
    {
        auto created = std::make_unique<wgpu_device>();
        created->configure(options);
        return created;
    }
} // namespace rendering_engine::gpu::backend::webgpu
