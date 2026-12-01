// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file factory.cpp
 * @brief Backend dispatch for @ref rendering_engine::gpu::create_device.
 *
 * Each concrete backend lives behind a small @c make_*_device free
 * function in its own translation unit (@c vk_factory.cpp,
 * @c d3d12_factory.cpp on Windows, @c mtl_factory.cpp in a build for an
 * Apple platform). The engine picks the backend from
 * @c rendering_engine::graphics_settings::backend at construction time.
 */

#include <stdexcept>

#include <core/log.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    std::unique_ptr<device> make_vk_device();
} // namespace rendering_engine::gpu::backend::vulkan

#if defined(_WIN32)
namespace rendering_engine::gpu::backend::d3d12
{
    std::unique_ptr<device> make_d3d12_device(const device_options& options);
} // namespace rendering_engine::gpu::backend::d3d12
#endif

#if defined(ALPHAENGINE_HAS_METAL)
namespace rendering_engine::gpu::backend::metal
{
    std::unique_ptr<device> make_mtl_device();
} // namespace rendering_engine::gpu::backend::metal
#endif

namespace rendering_engine::gpu
{
    namespace
    {
        // Whether this build has each optional backend, as constants so
        // that backend_available's cases stay distinct on every platform.
#if defined(_WIN32)
        constexpr bool d3d12_built = true;
#else
        constexpr bool d3d12_built = false;
#endif
#if defined(ALPHAENGINE_HAS_METAL)
        constexpr bool metal_built = true;
#else
        constexpr bool metal_built = false;
#endif
    } // namespace

    std::unique_ptr<device> create_device(backend_type type, const device_options& options)
    {
        switch (type)
        {
        case backend_type::vulkan:
            return backend::vulkan::make_vk_device();
        case backend_type::d3d12:
#if defined(_WIN32)
            return backend::d3d12::make_d3d12_device(options);
#else
            (void)options;
            LOG_FTL("create_device: the d3d12 backend is built on Windows only");
            throw std::runtime_error{"create_device: the d3d12 backend is built on Windows only"};
#endif
        case backend_type::metal:
#if defined(ALPHAENGINE_HAS_METAL)
            return backend::metal::make_mtl_device();
#else
            LOG_FTL("create_device: the metal backend is built for Apple platforms only");
            throw std::runtime_error{"create_device: the metal backend is built for Apple platforms only"};
#endif
        }
        LOG_FTL("create_device: unknown backend_type");
        throw std::runtime_error{"create_device: unknown backend_type"};
    }

    bool backend_available(backend_type type) noexcept
    {
        switch (type)
        {
        case backend_type::vulkan:
            return true;
        case backend_type::d3d12:
            return d3d12_built;
        case backend_type::metal:
            return metal_built;
        }
        return false;
    }
} // namespace rendering_engine::gpu
