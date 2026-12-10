// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_binary_cache.hpp
 * @brief The shader compiler's binary store over the derived data cache:
 *        a tools build's compiled SPIR-V and DXIL kept in its local store
 *        and shared with other machines through its shared layer, seeded
 *        from the entries an installed engine ships for its own variants.
 *
 * The shader module depends on @c core alone, so it reads and writes
 * binaries through @c rendering_engine::gpu::shader_binary_store
 * (gpu/shader_compiler.hpp), which the engine installs as this over its
 * @c assets::derived_data_cache (assets/derived_data_cache.hpp) before the
 * device comes up, keyed by @c gpu::shader_binary_key.
 *
 * The engine's @c sdk package of a tools configuration carries the entries
 * of the engine's own variants (@c shaders/variants.json) beside its
 * built-in content, in @ref engine_shader_cache_directory, which
 * @c alpha_shaderc @c --cache-out writes as a tools build compiles them.
 * A store given that directory as its seed reads an entry its cache lacks
 * from there and puts it into the cache, so a game built against the
 * package compiles none of the engine's variants on its first run.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string_view>

#include <rendering_engine/gpu/shader_compiler.hpp>

namespace assets
{
    class derived_data_cache;
} // namespace assets

namespace runtime
{
    /** @brief The directory, beside the engine's built-in content, holding the entries of its shader variants. */
    inline constexpr std::string_view engine_shader_cache_directory = "engine_shader_cache";

    /**
     * @brief The seed beside the engine's built-in content @p engine_content
     *        (its sibling @ref engine_shader_cache_directory), or an empty
     *        path when there is none.
     */
    std::filesystem::path find_engine_shader_cache(const std::filesystem::path& engine_content);

    /** @brief A shader binary store over a derived data cache, which must outlive it. */
    class shader_binary_cache final : public rendering_engine::gpu::shader_binary_store
    {
    public:
        /**
         * @brief A store over @p cache that, when @p seed is not empty, takes
         *        what the cache lacks from the derived data store at @p seed,
         *        which it only reads.
         */
        explicit shader_binary_cache(assets::derived_data_cache& cache, const std::filesystem::path& seed = {});
        ~shader_binary_cache() override;

        shader_binary_cache(const shader_binary_cache&) = delete;
        shader_binary_cache& operator=(const shader_binary_cache&) = delete;

        /** @brief The binary under @p key, local first, then the seed, and whether the shared layer served it. */
        std::optional<found> get(std::string_view key) override;

        /** @brief Stores @p bytes under @p key in the local store and the shared one. */
        void put(std::string_view key, std::span<const std::byte> bytes) override;

        /** @brief Binaries the seed served, each then put into the cache. */
        std::size_t seeded() const
        {
            const std::lock_guard lock{m_mutex};
            return m_seeded;
        }

    private:
        assets::derived_data_cache& m_cache;
        std::unique_ptr<assets::derived_data_cache> m_seed;
        std::size_t m_seeded{0};
        // Compiles on several threads call it at once (gpu/shader_compiler.hpp).
        mutable std::mutex m_mutex;
    };
} // namespace runtime
