// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/shader_binary_cache.hpp>

#include <mutex>
#include <system_error>
#include <utility>

#include <assets/derived_data_cache.hpp>

namespace runtime
{
    std::filesystem::path find_engine_shader_cache(const std::filesystem::path& engine_content)
    {
        if (engine_content.empty())
        {
            return {};
        }
        // The content root may be named with a trailing separator, whose parent is the root itself.
        const std::filesystem::path root =
            engine_content.has_filename() ? engine_content : engine_content.parent_path();
        std::filesystem::path seed = root.parent_path() / engine_shader_cache_directory;
        std::error_code error;
        return std::filesystem::is_directory(seed, error) ? seed : std::filesystem::path{};
    }

    shader_binary_cache::shader_binary_cache(assets::derived_data_cache& cache, const std::filesystem::path& seed)
        : m_cache{cache}
    {
        if (!seed.empty())
        {
            m_seed = std::make_unique<assets::derived_data_cache>(seed);
        }
    }

    shader_binary_cache::~shader_binary_cache() = default;

    std::optional<shader_binary_cache::found> shader_binary_cache::get(std::string_view key)
    {
        // The cache counts a hit its shared layer served; the lock keeps the other compiles' gets out, so the count
        // moving over this call says it was this one.
        const std::lock_guard lock{m_mutex};
        const std::size_t shared_before = m_cache.shared_hits();
        if (std::optional<std::vector<std::byte>> bytes = m_cache.get(key); bytes.has_value())
        {
            return found{std::move(*bytes), m_cache.shared_hits() > shared_before};
        }
        if (m_seed == nullptr)
        {
            return std::nullopt;
        }
        std::optional<std::vector<std::byte>> seeded = m_seed->get(key);
        if (!seeded.has_value())
        {
            return std::nullopt;
        }
        m_cache.put(key, *seeded);
        ++m_seeded;
        return found{std::move(*seeded), false};
    }

    void shader_binary_cache::put(std::string_view key, std::span<const std::byte> bytes)
    {
        const std::lock_guard lock{m_mutex};
        m_cache.put(key, bytes);
    }
} // namespace runtime
