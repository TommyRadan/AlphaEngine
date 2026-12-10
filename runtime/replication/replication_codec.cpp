// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/replication/replication_codec.hpp>

#include <bit>
#include <cstring>
#include <type_traits>
#include <utility>
#include <variant>

namespace runtime::replication
{
    namespace
    {
        // The most entries of a list or an object a reader accepts, so a corrupt count cannot ask for gigabytes.
        constexpr std::uint64_t k_max_count = 1u << 16;
        // The deepest object a reader follows.
        constexpr int k_max_depth = 8;

        bool same_float(float a, float b) noexcept
        {
            return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
        }

        template<std::size_t N>
        void floats(byte_writer& out, const float (&values)[N])
        {
            for (const float value : values)
            {
                out.f32(value);
            }
        }

        std::optional<field_value> decode_value_at(byte_reader& in, int depth);

        std::optional<object_value> decode_object(byte_reader& in, int depth)
        {
            object_value object;
            std::uint64_t count = 0;
            if (depth > k_max_depth || !in.text(object.type) || !in.varint(count) || count > k_max_count)
            {
                return std::nullopt;
            }
            for (std::uint64_t index = 0; index < count; ++index)
            {
                field_entry entry;
                if (!in.text(entry.name))
                {
                    return std::nullopt;
                }
                std::optional<field_value> value = decode_value_at(in, depth + 1);
                if (!value)
                {
                    return std::nullopt;
                }
                entry.value = std::move(*value);
                object.fields.push_back(std::move(entry));
            }
            return object;
        }

        std::optional<field_value> decode_value_at(byte_reader& in, int depth)
        {
            std::uint8_t kind = 0;
            if (!in.u8(kind))
            {
                return std::nullopt;
            }
            const auto read_floats = [&in](float* out, int count)
            {
                for (int index = 0; index < count; ++index)
                {
                    if (!in.f32(out[index]))
                    {
                        return false;
                    }
                }
                return true;
            };
            switch (kind)
            {
            case 0:
            {
                std::uint8_t flag = 0;
                return in.u8(flag) && flag <= 1 ? std::optional<field_value>{flag == 1} : std::nullopt;
            }
            case 1:
            {
                std::int64_t value = 0;
                return in.svarint(value) ? std::optional<field_value>{value} : std::nullopt;
            }
            case 2:
            {
                float value = 0.0f;
                return in.f32(value) ? std::optional<field_value>{value} : std::nullopt;
            }
            case 3:
            {
                float v[2]{};
                return read_floats(v, 2) ? std::optional<field_value>{core::math::vec2{v[0], v[1]}} : std::nullopt;
            }
            case 4:
            {
                float v[3]{};
                return read_floats(v, 3) ? std::optional<field_value>{core::math::vec3{v[0], v[1], v[2]}}
                                         : std::nullopt;
            }
            case 5:
            {
                float v[4]{};
                return read_floats(v, 4) ? std::optional<field_value>{core::math::vec4{v[0], v[1], v[2], v[3]}}
                                         : std::nullopt;
            }
            case 6:
            {
                float v[4]{};
                return read_floats(v, 4) ? std::optional<field_value>{core::math::quat{v[0], v[1], v[2], v[3]}}
                                         : std::nullopt;
            }
            case 7:
            {
                std::string value;
                return in.text(value) ? std::optional<field_value>{std::move(value)} : std::nullopt;
            }
            case 8:
            {
                std::optional<object_value> object = decode_object(in, depth);
                return object ? std::optional<field_value>{std::move(*object)} : std::nullopt;
            }
            case 9:
            {
                std::uint64_t count = 0;
                if (!in.varint(count) || count > k_max_count)
                {
                    return std::nullopt;
                }
                std::vector<core::math::vec3> points(static_cast<std::size_t>(count));
                for (core::math::vec3& point : points)
                {
                    if (!in.f32(point.x) || !in.f32(point.y) || !in.f32(point.z))
                    {
                        return std::nullopt;
                    }
                }
                return field_value{std::move(points)};
            }
            case 10:
            {
                core::math::dvec3 point;
                return in.f64(point.x) && in.f64(point.y) && in.f64(point.z) ? std::optional<field_value>{point}
                                                                             : std::nullopt;
            }
            default:
                return std::nullopt;
            }
        }
    } // namespace

    void byte_writer::u8(std::uint8_t value)
    {
        m_data.push_back(static_cast<std::byte>(value));
    }

    void byte_writer::u16(std::uint16_t value)
    {
        u8(static_cast<std::uint8_t>(value & 0xffu));
        u8(static_cast<std::uint8_t>(value >> 8));
    }

    void byte_writer::u32(std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8)
        {
            u8(static_cast<std::uint8_t>((value >> shift) & 0xffu));
        }
    }

    void byte_writer::f32(float value)
    {
        u32(std::bit_cast<std::uint32_t>(value));
    }

    void byte_writer::f64(double value)
    {
        const auto bits = std::bit_cast<std::uint64_t>(value);
        u32(static_cast<std::uint32_t>(bits));
        u32(static_cast<std::uint32_t>(bits >> 32));
    }

    void byte_writer::varint(std::uint64_t value)
    {
        while (value >= 0x80u)
        {
            u8(static_cast<std::uint8_t>((value & 0x7fu) | 0x80u));
            value >>= 7;
        }
        u8(static_cast<std::uint8_t>(value));
    }

    void byte_writer::svarint(std::int64_t value)
    {
        const auto bits = static_cast<std::uint64_t>(value);
        varint((bits << 1) ^ (value < 0 ? ~std::uint64_t{0} : std::uint64_t{0}));
    }

    void byte_writer::bytes(std::span<const std::byte> data)
    {
        m_data.insert(m_data.end(), data.begin(), data.end());
    }

    void byte_writer::text(std::string_view value)
    {
        varint(value.size());
        bytes(std::as_bytes(std::span{value.data(), value.size()}));
    }

    void byte_writer::truncate(std::size_t size)
    {
        if (size < m_data.size())
        {
            m_data.resize(size);
        }
    }

    bool byte_reader::take(void* out, std::size_t count) noexcept
    {
        if (!m_good || m_data.size() - m_offset < count)
        {
            m_good = false;
            return false;
        }
        std::memcpy(out, m_data.data() + m_offset, count);
        m_offset += count;
        return true;
    }

    std::span<const std::byte> byte_reader::take_span(std::size_t count) noexcept
    {
        if (!m_good || m_data.size() - m_offset < count)
        {
            m_good = false;
            return {};
        }
        const std::span<const std::byte> out = m_data.subspan(m_offset, count);
        m_offset += count;
        return out;
    }

    bool byte_reader::u8(std::uint8_t& value) noexcept
    {
        return take(&value, 1);
    }

    bool byte_reader::u16(std::uint16_t& value) noexcept
    {
        std::uint8_t bytes[2]{};
        if (!take(bytes, 2))
        {
            return false;
        }
        value = static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
        return true;
    }

    bool byte_reader::u32(std::uint32_t& value) noexcept
    {
        std::uint8_t bytes[4]{};
        if (!take(bytes, 4))
        {
            return false;
        }
        value = static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) |
                (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
        return true;
    }

    bool byte_reader::f32(float& value) noexcept
    {
        std::uint32_t bits = 0;
        if (!u32(bits))
        {
            return false;
        }
        value = std::bit_cast<float>(bits);
        return true;
    }

    bool byte_reader::f64(double& value) noexcept
    {
        std::uint32_t low = 0;
        std::uint32_t high = 0;
        if (!u32(low) || !u32(high))
        {
            return false;
        }
        value = std::bit_cast<double>(static_cast<std::uint64_t>(high) << 32 | low);
        return true;
    }

    bool byte_reader::varint(std::uint64_t& value) noexcept
    {
        value = 0;
        for (int shift = 0; shift < 64; shift += 7)
        {
            std::uint8_t byte = 0;
            if (!u8(byte))
            {
                return false;
            }
            value |= static_cast<std::uint64_t>(byte & 0x7fu) << shift;
            if ((byte & 0x80u) == 0)
            {
                return true;
            }
        }
        m_good = false;
        return false;
    }

    bool byte_reader::svarint(std::int64_t& value) noexcept
    {
        std::uint64_t bits = 0;
        if (!varint(bits))
        {
            return false;
        }
        value = static_cast<std::int64_t>(bits >> 1) ^ -static_cast<std::int64_t>(bits & 1u);
        return true;
    }

    bool byte_reader::text(std::string& value)
    {
        std::uint64_t size = 0;
        if (!varint(size) || size > remaining())
        {
            m_good = false;
            return false;
        }
        value.resize(static_cast<std::size_t>(size));
        return take(value.data(), value.size());
    }

    void encode_value(byte_writer& out, const field_value& value)
    {
        out.u8(static_cast<std::uint8_t>(value.index()));
        std::visit(
            [&out](const auto& held)
            {
                using held_type = std::decay_t<decltype(held)>;
                if constexpr (std::is_same_v<held_type, bool>)
                {
                    out.u8(held ? 1 : 0);
                }
                else if constexpr (std::is_same_v<held_type, std::int64_t>)
                {
                    out.svarint(held);
                }
                else if constexpr (std::is_same_v<held_type, float>)
                {
                    out.f32(held);
                }
                else if constexpr (std::is_same_v<held_type, core::math::vec2>)
                {
                    floats(out, {held.x, held.y});
                }
                else if constexpr (std::is_same_v<held_type, core::math::vec3>)
                {
                    floats(out, {held.x, held.y, held.z});
                }
                else if constexpr (std::is_same_v<held_type, core::math::vec4>)
                {
                    floats(out, {held.x, held.y, held.z, held.w});
                }
                else if constexpr (std::is_same_v<held_type, core::math::quat>)
                {
                    floats(out, {held.w, held.x, held.y, held.z});
                }
                else if constexpr (std::is_same_v<held_type, std::string>)
                {
                    out.text(held);
                }
                else if constexpr (std::is_same_v<held_type, object_value>)
                {
                    out.text(held.type);
                    out.varint(held.fields.size());
                    for (const field_entry& entry : held.fields)
                    {
                        out.text(entry.name);
                        encode_value(out, entry.value);
                    }
                }
                else if constexpr (std::is_same_v<held_type, core::math::dvec3>)
                {
                    out.f64(held.x);
                    out.f64(held.y);
                    out.f64(held.z);
                }
                else
                {
                    out.varint(held.size());
                    for (const core::math::vec3& point : held)
                    {
                        floats(out, {point.x, point.y, point.z});
                    }
                }
            },
            value);
    }

    std::optional<field_value> decode_value(byte_reader& in)
    {
        return decode_value_at(in, 0);
    }

    bool same_value(const field_value& a, const field_value& b) noexcept
    {
        if (a.index() != b.index())
        {
            return false;
        }
        return std::visit(
            [&b](const auto& held) -> bool
            {
                using held_type = std::decay_t<decltype(held)>;
                const held_type& other = std::get<held_type>(b);
                if constexpr (std::is_same_v<held_type, float>)
                {
                    return same_float(held, other);
                }
                else if constexpr (std::is_same_v<held_type, core::math::vec2>)
                {
                    return same_float(held.x, other.x) && same_float(held.y, other.y);
                }
                else if constexpr (std::is_same_v<held_type, core::math::vec3>)
                {
                    return same_float(held.x, other.x) && same_float(held.y, other.y) && same_float(held.z, other.z);
                }
                else if constexpr (std::is_same_v<held_type, core::math::vec4> ||
                                   std::is_same_v<held_type, core::math::quat>)
                {
                    return same_float(held.x, other.x) && same_float(held.y, other.y) && same_float(held.z, other.z) &&
                           same_float(held.w, other.w);
                }
                else if constexpr (std::is_same_v<held_type, object_value>)
                {
                    if (held.type != other.type || held.fields.size() != other.fields.size())
                    {
                        return false;
                    }
                    for (std::size_t index = 0; index < held.fields.size(); ++index)
                    {
                        if (held.fields[index].name != other.fields[index].name ||
                            !same_value(held.fields[index].value, other.fields[index].value))
                        {
                            return false;
                        }
                    }
                    return true;
                }
                else if constexpr (std::is_same_v<held_type, std::vector<core::math::vec3>>)
                {
                    if (held.size() != other.size())
                    {
                        return false;
                    }
                    for (std::size_t index = 0; index < held.size(); ++index)
                    {
                        if (!same_float(held[index].x, other[index].x) || !same_float(held[index].y, other[index].y) ||
                            !same_float(held[index].z, other[index].z))
                        {
                            return false;
                        }
                    }
                    return true;
                }
                else
                {
                    return held == other;
                }
            },
            a);
    }

    std::size_t encode_delta(byte_writer& out, const entity_state* baseline, const entity_state& current)
    {
        const bool full = baseline == nullptr || baseline->size() != current.size();
        std::vector<std::uint8_t> mask((current.size() + 7) / 8, 0);
        std::size_t written = 0;
        for (std::size_t index = 0; index < current.size(); ++index)
        {
            if (full || !same_value((*baseline)[index], current[index]))
            {
                mask[index / 8] = static_cast<std::uint8_t>(mask[index / 8] | (1u << (index % 8)));
                ++written;
            }
        }
        out.varint(current.size());
        for (const std::uint8_t byte : mask)
        {
            out.u8(byte);
        }
        for (std::size_t index = 0; index < current.size(); ++index)
        {
            if ((mask[index / 8] & (1u << (index % 8))) != 0)
            {
                encode_value(out, current[index]);
            }
        }
        return written;
    }

    std::optional<entity_state> decode_delta(byte_reader& in, const entity_state* baseline)
    {
        std::uint64_t count = 0;
        if (!in.varint(count) || count > k_max_count)
        {
            return std::nullopt;
        }
        std::vector<std::uint8_t> mask(static_cast<std::size_t>((count + 7) / 8));
        for (std::uint8_t& byte : mask)
        {
            if (!in.u8(byte))
            {
                return std::nullopt;
            }
        }
        const bool usable = baseline != nullptr && baseline->size() == count;
        entity_state state = usable ? *baseline : entity_state(static_cast<std::size_t>(count));
        for (std::size_t index = 0; index < count; ++index)
        {
            if ((mask[index / 8] & (1u << (index % 8))) != 0)
            {
                std::optional<field_value> value = decode_value(in);
                if (!value)
                {
                    return std::nullopt;
                }
                state[index] = std::move(*value);
            }
            else if (!usable)
            {
                // A value the delta leaves out needs a baseline to come from.
                return std::nullopt;
            }
        }
        return state;
    }
} // namespace runtime::replication
