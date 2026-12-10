// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_binary_cache.hpp
 * @brief The shader compiler's binary store over the derived data cache:
 *        a tools build's compiled SPIR-V and DXIL kept in its local store
 *        and shared with other machines through its shared layer.
 *
 * The shader module depends on @c core alone, so it reads and writes
 * binaries through @c rendering_engine::gpu::shader_binary_store
 * (gpu/shader_compiler.hpp), which the engine installs as this over its
 * @c assets::derived_data_cache (assets/derived_data_cache.hpp) before the
 * device comes up, keyed by @c gpu::shader_binary_key.
 */

#pragma once

#include <rendering_engine/gpu/shader_compiler.hpp>

namespace assets
{
    class derived_data_cache;
} // namespace assets

namespace runtime
{
    /** @brief A shader binary store over a derived data cache, which must outlive it. */
    class shader_binary_cache final : public rendering_engine::gpu::shader_binary_store
    {
    public:
        explicit shader_binary_cache(assets::derived_data_cache& cache) noexcept : m_cache{cache} {}

        /** @brief The binary under @p key, local first, and whether the shared layer served it. */
        std::optional<found> get(std::string_view key) override;

        /** @brief Stores @p bytes under @p key in the local store and the shared one. */
        void put(std::string_view key, std::span<const std::byte> bytes) override;

    private:
        assets::derived_data_cache& m_cache;
    };
} // namespace runtime
