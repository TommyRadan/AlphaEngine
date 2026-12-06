// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/shader_dxil_reflection.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>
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

        // The container's part count, the word after its size; the part
        // offsets, in bytes from the container's start, follow the header.
        constexpr std::size_t container_part_count_word = 7;
        // "ISG1", the four-character code of the input signature part,
        // which a part header (the code, then the part's size in bytes)
        // starts.
        constexpr uint32_t input_signature_part = 0x31475349u;
        constexpr std::size_t part_header_bytes = 8;
        // The signature: its element count and the offset of its first
        // element, then the elements, each eight words (stream, the offset
        // of its semantic name, its semantic index, system value, component
        // type, register, masks, minimum precision). Offsets count from the
        // signature's start, after the part header.
        constexpr std::size_t signature_header_bytes = 8;
        constexpr std::size_t signature_element_bytes = 32;
        constexpr std::size_t element_name_byte = 4;
        constexpr std::size_t element_index_byte = 8;
        // The semantic the DXIL rewrite gives a located input (shader_dxil_rewrite.hpp).
        constexpr std::string_view location_semantic = "LOC";

        uint32_t read_word(std::span<const std::byte> bytes, std::size_t offset)
        {
            uint32_t word = 0;
            std::memcpy(&word, bytes.data() + offset, sizeof(word));
            return word;
        }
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

    std::optional<std::vector<uint32_t>> dxil_input_locations(std::span<const uint32_t> container)
    {
        if (container.size() < container_header_words || container[0] != dxil_magic ||
            container[container_size_word] != container.size_bytes())
        {
            return std::nullopt;
        }
        const std::span<const std::byte> bytes = std::as_bytes(container);
        const uint32_t part_count = container[container_part_count_word];
        if (part_count > container.size() - container_header_words)
        {
            return std::nullopt;
        }
        for (uint32_t part = 0; part < part_count; ++part)
        {
            const uint32_t part_offset = container[container_header_words + part];
            if (part_offset > bytes.size() || bytes.size() - part_offset < part_header_bytes ||
                read_word(bytes, part_offset) != input_signature_part)
            {
                continue;
            }
            const uint32_t part_size = read_word(bytes, part_offset + 4);
            if (part_size > bytes.size() - part_offset - part_header_bytes || part_size < signature_header_bytes)
            {
                return std::nullopt;
            }
            const std::span<const std::byte> signature = bytes.subspan(part_offset + part_header_bytes, part_size);
            const uint32_t element_count = read_word(signature, 0);
            const uint32_t first_element = read_word(signature, 4);
            if (first_element > signature.size() ||
                (signature.size() - first_element) / signature_element_bytes < element_count)
            {
                return std::nullopt;
            }
            std::vector<uint32_t> locations;
            for (uint32_t element = 0; element < element_count; ++element)
            {
                const std::size_t at = first_element + element * signature_element_bytes;
                const uint32_t name_offset = read_word(signature, at + element_name_byte);
                if (name_offset >= signature.size())
                {
                    return std::nullopt;
                }
                const auto* const name_start = reinterpret_cast<const char*>(signature.data() + name_offset);
                const std::size_t name_room = signature.size() - name_offset;
                const auto* const name_end = std::find(name_start, name_start + name_room, '\0');
                if (name_end == name_start + name_room)
                {
                    return std::nullopt;
                }
                if (std::string_view{name_start, static_cast<std::size_t>(name_end - name_start)} == location_semantic)
                {
                    locations.push_back(read_word(signature, at + element_index_byte));
                }
            }
            std::sort(locations.begin(), locations.end());
            locations.erase(std::unique(locations.begin(), locations.end()), locations.end());
            return locations;
        }
        return std::nullopt;
    }
} // namespace rendering_engine::gpu
