// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/shader_dxil_reflection.hpp>

#include <cstddef>
#include <utility>

namespace rendering_engine::gpu
{
    namespace
    {
        // "DXBC", the first word of a DXIL container.
        constexpr uint32_t dxil_magic = 0x43425844u;
        // The container header: the magic, a 16-byte digest, the version,
        // then the container's size in bytes and its part count.
        constexpr std::size_t container_size_word = 6;
        constexpr std::size_t container_header_words = 8;
        // The record's tag, version, flags and binding count.
        constexpr std::size_t record_header_words = 4;
        constexpr std::size_t binding_words = 4;
        constexpr uint32_t instance_index_flag = 1u;
        constexpr uint32_t raw_flag = 1u << 8;
        constexpr uint32_t kind_mask = 0xffu;
    } // namespace

    std::optional<dxil_code> split_dxil_code(std::span<const uint32_t> code)
    {
        if (code.size() < container_header_words || code[0] != dxil_magic)
        {
            return std::nullopt;
        }
        const uint32_t container_bytes = code[container_size_word];
        if (container_bytes % sizeof(uint32_t) != 0 || container_bytes / sizeof(uint32_t) < container_header_words ||
            container_bytes / sizeof(uint32_t) > code.size())
        {
            return std::nullopt;
        }
        dxil_code split;
        split.container = code.first(container_bytes / sizeof(uint32_t));
        const std::span<const uint32_t> record = code.subspan(split.container.size());
        if (record.empty())
        {
            return split;
        }
        if (record.size() < record_header_words || record[0] != dxil_reflection_tag ||
            record[1] != dxil_reflection_version || (record[2] & ~instance_index_flag) != 0)
        {
            return std::nullopt;
        }
        const std::size_t count = record[3];
        if ((record.size() - record_header_words) / binding_words != count ||
            (record.size() - record_header_words) % binding_words != 0)
        {
            return std::nullopt;
        }
        dxil_reflection reflection;
        reflection.instance_index = (record[2] & instance_index_flag) != 0;
        reflection.bindings.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const std::span<const uint32_t> words =
                record.subspan(record_header_words + i * binding_words, binding_words);
            const uint32_t kind = words[2] & kind_mask;
            if ((words[2] & ~(kind_mask | raw_flag)) != 0 || kind > static_cast<uint32_t>(dxil_register_class::sampler))
            {
                return std::nullopt;
            }
            dxil_binding binding;
            binding.space = words[0];
            binding.reg = words[1];
            binding.kind = static_cast<dxil_register_class>(kind);
            binding.raw = (words[2] & raw_flag) != 0;
            binding.structure_stride = words[3];
            reflection.bindings.push_back(binding);
        }
        split.reflection = std::move(reflection);
        return split;
    }

    void append_dxil_reflection(std::vector<uint32_t>& code, const dxil_reflection& reflection)
    {
        code.reserve(code.size() + record_header_words + reflection.bindings.size() * binding_words);
        code.push_back(dxil_reflection_tag);
        code.push_back(dxil_reflection_version);
        code.push_back(reflection.instance_index ? instance_index_flag : 0u);
        code.push_back(static_cast<uint32_t>(reflection.bindings.size()));
        for (const dxil_binding& binding : reflection.bindings)
        {
            code.push_back(binding.space);
            code.push_back(binding.reg);
            code.push_back(static_cast<uint32_t>(binding.kind) | (binding.raw ? raw_flag : 0u));
            code.push_back(binding.structure_stride);
        }
    }
} // namespace rendering_engine::gpu
