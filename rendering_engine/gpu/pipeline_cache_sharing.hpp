// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file pipeline_cache_sharing.hpp
 * @brief A backend's pipeline cache shared with other machines through the
 *        binary store the engine installs (gpu/shader_compiler.hpp,
 *        @ref set_shader_binary_store: a tools build's derived data cache).
 *
 * A pipeline cache is only good on the GPU and driver that wrote it, so it
 * is shared under its backend's identity of the GPU (@ref
 * shared_pipeline_cache_key): Vulkan's vendor, device, driver version and
 * @c pipelineCacheUUID; Direct3D 12's adapter and user-mode driver
 * version; Metal's device and operating system. A teammate on the same GPU
 * and driver then starts with the pipelines another compiled. Each backend
 * still checks what it is handed as it does its own file's: Vulkan the
 * cache header, Direct3D 12 and Metal by loading it, starting empty when
 * that fails. WebGPU keeps no pipeline cache to share.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine::gpu
{
    /**
     * @brief The key a pipeline cache's @p part (a backend's file, such as
     *        @c "vulkan" or @c "d3d12-library") of the GPU @p identity is
     *        shared under: 64 lowercase hex digits.
     */
    ALPHA_API std::string shared_pipeline_cache_key(std::string_view part, std::string_view identity);

    /** @brief The shared copy under @p key, or nothing when there is none or no store is installed. */
    ALPHA_API std::optional<std::vector<std::byte>> fetch_shared_pipeline_cache(std::string_view key);

    /** @brief Shares @p bytes under @p key; nothing when no store is installed. */
    ALPHA_API void share_pipeline_cache(std::string_view key, std::span<const std::byte> bytes);

    /**
     * @brief Writes the shared copy under @p key to @p file when @p file does
     *        not exist, for a backend that opens its cache from a file.
     * @return Whether it wrote it.
     */
    ALPHA_API bool fetch_shared_pipeline_cache_file(const std::filesystem::path& file, std::string_view key);

    /** @brief Shares the bytes of @p file under @p key, when it can be read. */
    ALPHA_API void share_pipeline_cache_file(const std::filesystem::path& file, std::string_view key);
} // namespace rendering_engine::gpu
