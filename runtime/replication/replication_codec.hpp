// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file replication_codec.hpp
 * @brief The wire form of replication: a byte writer and reader with
 *        variable-length integers, reflected field values, and an entity's
 *        state encoded as the values that differ from a baseline.
 *
 * A replicated entity's state is the list of its replicated properties'
 * values, in the order its @c replicated component names them
 * (runtime/replication/replicated_component.hpp), the same on both sides.
 * @ref encode_delta writes the values of @p current that differ from
 * @p baseline (all of them without one) after a bit mask of which ones it
 * wrote; @ref decode_delta applies them to the baseline, so the receiver
 * rebuilds the state from the baseline it holds: delta compression.
 *
 * A value carries its kind as a byte, so a reader never misreads one whose
 * kind differs from what it expected: a bool takes a byte, an integer a
 * zig-zag variable-length integer, a number four bytes, a vector or
 * quaternion its floats, a string its length and bytes. A float is
 * written bit for bit, so a value that did not change is never resent
 * because of rounding.
 *
 * Device-free: the unit tests round-trip every kind of value.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <runtime/reflection.hpp>

namespace runtime::replication
{
    /** @brief Appends bytes, integers and values to a buffer. */
    class ALPHA_API byte_writer
    {
    public:
        void u8(std::uint8_t value);
        void u16(std::uint16_t value);
        void u32(std::uint32_t value);
        void f32(float value);
        void f64(double value);
        /** @brief An unsigned integer in 7-bit groups, low first, the high bit set on every byte but the last. */
        void varint(std::uint64_t value);
        /** @brief A signed integer, zig-zag encoded so small negatives stay short. */
        void svarint(std::int64_t value);
        void bytes(std::span<const std::byte> data);
        /** @brief Its length as a varint, then its bytes. */
        void text(std::string_view value);

        const std::vector<std::byte>& data() const noexcept
        {
            return m_data;
        }

        std::size_t size() const noexcept
        {
            return m_data.size();
        }

        /** @brief Drops what was written past @p size: undoes a write that did not fit. */
        void truncate(std::size_t size);

    private:
        std::vector<std::byte> m_data;
    };

    /** @brief Reads what a @ref byte_writer wrote; every read past the end fails and leaves the reader failed. */
    class ALPHA_API byte_reader
    {
    public:
        explicit byte_reader(std::span<const std::byte> data) noexcept : m_data{data} {}

        bool u8(std::uint8_t& value) noexcept;
        bool u16(std::uint16_t& value) noexcept;
        bool u32(std::uint32_t& value) noexcept;
        bool f32(float& value) noexcept;
        bool f64(double& value) noexcept;
        bool varint(std::uint64_t& value) noexcept;
        bool svarint(std::int64_t& value) noexcept;
        bool text(std::string& value);

        /** @brief Whether every read so far succeeded. */
        bool good() const noexcept
        {
            return m_good;
        }

        /** @brief Whether every byte has been read. */
        bool done() const noexcept
        {
            return m_offset == m_data.size();
        }

        std::size_t remaining() const noexcept
        {
            return m_data.size() - m_offset;
        }

        /** @brief The next @p count bytes, read past; empty, and the reader failed, when fewer are left. */
        std::span<const std::byte> take_span(std::size_t count) noexcept;

    private:
        bool take(void* out, std::size_t count) noexcept;

        std::span<const std::byte> m_data;
        std::size_t m_offset{0};
        bool m_good{true};
    };

    /** @brief Writes @p value with its kind. */
    ALPHA_API void encode_value(byte_writer& out, const field_value& value);

    /** @brief Reads a value @ref encode_value wrote; nothing when the bytes are not one. */
    ALPHA_API std::optional<field_value> decode_value(byte_reader& in);

    /** @brief Whether @p a and @p b hold the same kind and the same value, floats compared bit for bit. */
    ALPHA_API bool same_value(const field_value& a, const field_value& b) noexcept;

    /** @brief An entity's replicated values, in its properties' order. */
    using entity_state = std::vector<field_value>;

    /**
     * @brief Writes the values of @p current that differ from @p baseline
     *        (every value when there is no baseline, or it holds another
     *        count): the count, a bit mask of the values written, then them.
     * @return How many values it wrote.
     */
    ALPHA_API std::size_t encode_delta(byte_writer& out, const entity_state* baseline, const entity_state& current);

    /**
     * @brief Reads what @ref encode_delta wrote and applies it to
     *        @p baseline (empty for none): the state it describes. Nothing
     *        when the bytes are not one, or a value is missing from both.
     */
    ALPHA_API std::optional<entity_state> decode_delta(byte_reader& in, const entity_state* baseline);

    /**
     * @brief The difference of two 16-bit sequence numbers, @p a - @p b,
     *        wrapping: positive when @p a is newer.
     */
    inline int sequence_difference(std::uint16_t a, std::uint16_t b) noexcept
    {
        return static_cast<std::int16_t>(static_cast<std::uint16_t>(a - b));
    }
} // namespace runtime::replication
