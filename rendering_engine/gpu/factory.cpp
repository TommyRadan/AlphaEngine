// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file factory.cpp
 * @brief Backend dispatch for @ref rendering_engine::gpu::create_device.
 *
 * Each concrete backend lives behind a small @c make_*_device free
 * function in its own translation unit (@c vk_factory.cpp,
 * @c d3d12_factory.cpp, @c mtl_factory.cpp), built when the build has the
 * backend (@c ALPHA_WITH_VULKAN, @c ALPHA_WITH_D3D12 on Windows,
 * @c ALPHA_WITH_METAL on Apple platforms, @c ALPHA_WITH_WEBGPU, @c wgpu_factory.cpp; cmake/features.cmake), and
 * the null backend (@c backend/null/null_factory.cpp) in every build. The
 * engine picks the backend from
 * @c rendering_engine::graphics_settings::backend at construction time.
 */

#include <stdexcept>
#include <string>

#include <alpha/config.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/device.hpp>

#if ALPHA_WITH_VULKAN
namespace rendering_engine::gpu::backend::vulkan
{
    std::unique_ptr<device> make_vk_device();
} // namespace rendering_engine::gpu::backend::vulkan
#endif

#if ALPHA_WITH_D3D12
namespace rendering_engine::gpu::backend::d3d12
{
    std::unique_ptr<device> make_d3d12_device(const device_options& options);
} // namespace rendering_engine::gpu::backend::d3d12
#endif

#if ALPHA_WITH_METAL
namespace rendering_engine::gpu::backend::metal
{
    std::unique_ptr<device> make_mtl_device();
} // namespace rendering_engine::gpu::backend::metal
#endif

#if ALPHA_WITH_WEBGPU
namespace rendering_engine::gpu::backend::webgpu
{
    std::unique_ptr<device> make_wgpu_device(const device_options& options);
} // namespace rendering_engine::gpu::backend::webgpu
#endif

namespace rendering_engine::gpu::backend::null
{
    std::unique_ptr<device> make_null_device();
} // namespace rendering_engine::gpu::backend::null

namespace rendering_engine::gpu
{
    namespace
    {
        [[noreturn]] void not_built(const char* backend)
        {
            LOG_FTL("create_device: this build has no %s backend", backend);
            throw std::runtime_error{std::string{"create_device: this build has no "} + backend + " backend"};
        }
    } // namespace

    std::unique_ptr<device> create_device(backend_type type, [[maybe_unused]] const device_options& options)
    {
        switch (type)
        {
        case backend_type::vulkan:
#if ALPHA_WITH_VULKAN
            return backend::vulkan::make_vk_device();
#else
            not_built("vulkan");
#endif
        case backend_type::d3d12:
#if ALPHA_WITH_D3D12
            return backend::d3d12::make_d3d12_device(options);
#else
            not_built("d3d12");
#endif
        case backend_type::metal:
#if ALPHA_WITH_METAL
            return backend::metal::make_mtl_device();
#else
            not_built("metal");
#endif
        case backend_type::webgpu:
#if ALPHA_WITH_WEBGPU
            return backend::webgpu::make_wgpu_device(options);
#else
            not_built("webgpu");
#endif
        case backend_type::null:
            return backend::null::make_null_device();
        }
        LOG_FTL("create_device: unknown backend_type");
        throw std::runtime_error{"create_device: unknown backend_type"};
    }

    bool backend_available(backend_type type) noexcept
    {
        switch (type)
        {
        // The named constants keep the cases distinct where two backends
        // are both off.
        case backend_type::vulkan:
            return alpha::config::vulkan;
        case backend_type::d3d12:
            return alpha::config::d3d12;
        case backend_type::metal:
            return alpha::config::metal;
        case backend_type::webgpu:
            return alpha::config::webgpu;
        case backend_type::null:
            return true;
        }
        return false;
    }
} // namespace rendering_engine::gpu
