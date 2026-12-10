// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/shader_binary_cache.hpp>

#include <utility>

#include <assets/derived_data_cache.hpp>

namespace runtime
{
    std::optional<shader_binary_cache::found> shader_binary_cache::get(std::string_view key)
    {
        // The cache counts a hit its shared layer served; the compiles run on one thread, so the count moving over
        // this call says it was this one.
        const std::size_t shared_before = m_cache.shared_hits();
        std::optional<std::vector<std::byte>> bytes = m_cache.get(key);
        if (!bytes.has_value())
        {
            return std::nullopt;
        }
        return found{std::move(*bytes), m_cache.shared_hits() > shared_before};
    }

    void shader_binary_cache::put(std::string_view key, std::span<const std::byte> bytes)
    {
        m_cache.put(key, bytes);
    }
} // namespace runtime
