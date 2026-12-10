// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file device.cpp
 * @brief Anchor for the @ref rendering_engine::gpu::device abstract
 *        interface — defines the out-of-line virtual destructor so the
 *        vtable and typeinfo are emitted in this single translation
 *        unit instead of every TU that includes @c device.hpp, plus
 *        the default bodies of the optional virtuals (the debug-name
 *        hooks a backend without labels leaves alone, the overlay
 *        renderer of a backend without one, the bindless accessors
 *        of a backend without the bindless tier, and the debug
 *        hot-reload hooks of a backend without hot reload, and the
 *        acceleration structures of a backend without ray queries).
 */

#include <rendering_engine/gpu/device.hpp>

#include <cstring>
#include <utility>

#include <core/log.hpp>

namespace rendering_engine::gpu
{
    device::~device() = default;

    shader_target device::shader_code_target() const noexcept
    {
        return shader_target::spirv;
    }

    void device::set_debug_name(buffer /*handle*/, const char* /*name*/) {}

    void device::set_debug_name(texture /*handle*/, const char* /*name*/) {}

    void device::set_debug_name(sampler /*handle*/, const char* /*name*/) {}

    void device::set_debug_name(pipeline /*handle*/, const char* /*name*/) {}

    void device::set_debug_name(render_target /*handle*/, const char* /*name*/) {}

    std::unique_ptr<overlay_renderer> device::create_overlay_renderer()
    {
        return nullptr;
    }

    bool device::map_rasterization_rate(const rasterization_rate_map& /*map*/, rasterization_rate_layout& /*layout*/)
    {
        return false;
    }

#if defined(ALPHAENGINE_TOOLS)
    bool device::reload_shader_modules(const std::vector<shader_module_update>& /*updates*/)
    {
        return false;
    }

    bool device::shader_module_live(shader_module /*module*/)
    {
        return false;
    }
#endif

    bind_group_layout device::bindless_bind_group_layout() const noexcept
    {
        return {};
    }

    bind_group device::bindless_bind_group() const noexcept
    {
        return {};
    }

    texture device::placeholder_texture(texture_dimension /*dimension*/) const noexcept
    {
        return {};
    }

    bindless_index device::texture_bindless_index(texture /*texture_handle*/) const
    {
        return invalid_bindless_index;
    }

    bindless_index device::texture_sampler_bindless_index(texture /*texture_handle*/) const
    {
        return invalid_bindless_index;
    }

    bindless_index device::sampler_bindless_index(sampler /*sampler_handle*/) const
    {
        return invalid_bindless_index;
    }

    upload_allocation upload(device& gpu, const void* data, size_t size)
    {
        upload_allocation allocation = gpu.allocate_upload(size);
        if (allocation.valid())
        {
            std::memcpy(allocation.data, data, size);
        }
        return allocation;
    }

    acceleration_structure device::create_acceleration_structure(const acceleration_structure_descriptor& descriptor)
    {
        LOG_WRN("create_acceleration_structure: this device has no ray queries; no structure %s%s",
                descriptor.debug_name != nullptr ? "created for " : "created",
                descriptor.debug_name != nullptr ? descriptor.debug_name : "");
        return {};
    }

    uint64_t device::acceleration_structure_compacted_size(acceleration_structure /*source*/)
    {
        return 0;
    }

    acceleration_structure device::create_compacted_acceleration_structure(acceleration_structure /*source*/)
    {
        return {};
    }

    std::unique_ptr<command_encoder> device::create_async_compute_encoder()
    {
        return create_command_encoder();
    }

    uint64_t device::submit_async(std::unique_ptr<command_encoder> encoder)
    {
        submit(std::move(encoder));
        return 0;
    }

    void device::wait_async(uint64_t value)
    {
        (void)value;
    }
} // namespace rendering_engine::gpu
