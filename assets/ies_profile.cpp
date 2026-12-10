// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/ies_profile.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <locale>
#include <numbers>
#include <sstream>

#include <core/math/math.hpp>

namespace assets
{
    namespace
    {
        constexpr std::array<char, 4> k_magic{'A', 'I', 'E', 'S'};

        // The photometric type of type C photometry, the third number of
        // the second line of numbers.
        constexpr int k_type_c = 1;

        // The most angles of either kind a file may give, well past any
        // measured fixture's, so a corrupt count cannot ask for gigabytes.
        constexpr std::size_t k_max_angles = 4096;

        void fail(std::string* error, std::string message)
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
        }

        // The numbers of an LM-63 file after its TILT line, separated by
        // white space or commas over any number of lines.
        class number_reader
        {
        public:
            explicit number_reader(std::string_view text) : m_text(text) {}

            bool next(double& value)
            {
                while (m_at < m_text.size() &&
                       (std::isspace(static_cast<unsigned char>(m_text[m_at])) != 0 || m_text[m_at] == ','))
                {
                    ++m_at;
                }
                if (m_at >= m_text.size())
                {
                    return false;
                }
                std::size_t end = m_at;
                while (end < m_text.size() && std::isspace(static_cast<unsigned char>(m_text[end])) == 0 &&
                       m_text[end] != ',')
                {
                    ++end;
                }
                // A classic-locale stream, so a decimal-comma process locale
                // cannot change what "0.5" means, rather than from_chars,
                // whose floating-point overloads not every supported
                // standard library ships.
                std::istringstream stream{std::string{m_text.substr(m_at, end - m_at)}};
                stream.imbue(std::locale::classic());
                stream >> value;
                if (stream.fail() || stream.peek() != std::char_traits<char>::eof() || !std::isfinite(value))
                {
                    return false;
                }
                m_at = end;
                return true;
            }

            bool next_count(std::size_t& count)
            {
                double value = 0.0;
                if (!next(value) || !(value >= 0.0) || value > static_cast<double>(k_max_angles) ||
                    value != std::floor(value))
                {
                    return false;
                }
                count = static_cast<std::size_t>(value);
                return true;
            }

            bool next_floats(std::vector<float>& out, std::size_t count)
            {
                out.resize(count);
                for (float& value : out)
                {
                    double read = 0.0;
                    if (!next(read))
                    {
                        return false;
                    }
                    value = static_cast<float>(read);
                }
                return true;
            }

        private:
            std::string_view m_text;
            std::size_t m_at{0};
        };

        // The line of @p text that starts at @p at, without its line ending,
        // and @p at moved past it.
        std::string_view next_line(std::string_view text, std::size_t& at)
        {
            const std::size_t start = at;
            std::size_t end = text.find('\n', start);
            if (end == std::string_view::npos)
            {
                end = text.size();
                at = text.size();
            }
            else
            {
                at = end + 1;
            }
            std::string_view line = text.substr(start, end - start);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            {
                line.remove_suffix(1);
            }
            while (!line.empty() && (line.front() == ' ' || line.front() == '\t'))
            {
                line.remove_prefix(1);
            }
            return line;
        }

        bool ascending(const std::vector<float>& values)
        {
            return std::is_sorted(values.begin(), values.end()) &&
                   std::adjacent_find(values.begin(), values.end()) == values.end();
        }

        // Where @p angle lies among @p angles (ascending): the index of the
        // entry at or below it and the fraction toward the next, clamped to
        // the ends.
        void locate(const std::vector<float>& angles, float angle, std::size_t& index, float& fraction)
        {
            if (angles.size() < 2 || angle <= angles.front())
            {
                index = 0;
                fraction = 0.0f;
                return;
            }
            if (angle >= angles.back())
            {
                index = angles.size() - 2;
                fraction = 1.0f;
                return;
            }
            const auto above = std::upper_bound(angles.begin(), angles.end(), angle);
            index = static_cast<std::size_t>(above - angles.begin()) - 1;
            const float span = angles[index + 1] - angles[index];
            fraction = span > 0.0f ? (angle - angles[index]) / span : 0.0f;
        }

        // The horizontal angle @p degrees folded into what a profile of
        // @p angles measures, by the symmetry its range states.
        float fold_horizontal(const std::vector<float>& angles, float degrees)
        {
            float h = std::fmod(degrees, 360.0f);
            if (h < 0.0f)
            {
                h += 360.0f;
            }
            const float first = angles.front();
            const float last = angles.back();
            if (first == 0.0f && last == 90.0f)
            {
                // Symmetric in each quadrant.
                if (h > 180.0f)
                {
                    h = 360.0f - h;
                }
                if (h > 90.0f)
                {
                    h = 180.0f - h;
                }
            }
            else if (first == 0.0f && last == 180.0f)
            {
                // Symmetric about the 0-180 plane.
                if (h > 180.0f)
                {
                    h = 360.0f - h;
                }
            }
            else if (first == 90.0f && last == 270.0f)
            {
                // Symmetric about the 90-270 plane.
                if (h < 90.0f)
                {
                    h = 180.0f - h;
                }
                else if (h > 270.0f)
                {
                    h = 540.0f - h;
                }
            }
            return h;
        }

        struct writer
        {
            std::vector<std::byte> bytes;

            template<typename T>
            void put(const T& value)
            {
                const std::size_t at = bytes.size();
                bytes.resize(at + sizeof(T));
                std::memcpy(bytes.data() + at, &value, sizeof(T));
            }
        };

        struct reader
        {
            std::span<const std::byte> bytes;
            std::size_t at{0};

            template<typename T>
            bool get(T& value)
            {
                if (bytes.size() - at < sizeof(T))
                {
                    return false;
                }
                std::memcpy(&value, bytes.data() + at, sizeof(T));
                at += sizeof(T);
                return true;
            }
        };
    } // namespace

    float ies_profile::candela_at(float vertical_degrees, float horizontal_degrees) const
    {
        if (vertical_angles.empty() || horizontal_angles.empty() ||
            candela.size() != vertical_angles.size() * horizontal_angles.size())
        {
            return 0.0f;
        }
        // No light leaves at a vertical angle the file does not measure; a
        // hair of slack keeps its own end angles inside.
        constexpr float slack = 1e-3f;
        if (vertical_degrees < vertical_angles.front() - slack || vertical_degrees > vertical_angles.back() + slack)
        {
            return 0.0f;
        }
        std::size_t v = 0;
        float fv = 0.0f;
        locate(vertical_angles, vertical_degrees, v, fv);
        const std::size_t rows = vertical_angles.size();
        const auto column = [&](std::size_t h)
        {
            const float* run = candela.data() + h * rows;
            if (rows < 2)
            {
                return run[0];
            }
            return run[v] + (run[v + 1] - run[v]) * fv;
        };
        if (horizontal_angles.size() < 2)
        {
            return column(0);
        }

        const float h = fold_horizontal(horizontal_angles, horizontal_degrees);
        const float first = horizontal_angles.front();
        const float last = horizontal_angles.back();
        if (h < first || h > last)
        {
            // A profile measured all the way round that stops short of 360
            // wraps from its last angle back to its first.
            const float span = (first + 360.0f) - last;
            const float into = h > last ? h - last : h + 360.0f - last;
            const float t = span > 0.0f ? std::clamp(into / span, 0.0f, 1.0f) : 0.0f;
            const float a = column(horizontal_angles.size() - 1);
            const float b = column(0);
            return a + (b - a) * t;
        }
        std::size_t index = 0;
        float fh = 0.0f;
        locate(horizontal_angles, h, index, fh);
        const float a = column(index);
        const float b = column(index + 1);
        return a + (b - a) * fh;
    }

    std::optional<ies_profile> parse_ies_profile(std::string_view text, std::string_view label, std::string* error)
    {
        const std::string name{label};
        // The keyword lines, up to and including the TILT line.
        std::size_t at = 0;
        std::string_view tilt;
        bool found_tilt = false;
        while (at < text.size())
        {
            const std::string_view line = next_line(text, at);
            if (line.starts_with("TILT=") || line.starts_with("TILT ="))
            {
                tilt = line.substr(line.find('=') + 1);
                while (!tilt.empty() && tilt.front() == ' ')
                {
                    tilt.remove_prefix(1);
                }
                found_tilt = true;
                break;
            }
        }
        if (!found_tilt)
        {
            fail(error, name + ": no TILT line, not an IESNA LM-63 file");
            return std::nullopt;
        }

        // TILT=NONE, or a tilt in a file of its own, which is not read: the
        // numbers follow at once. TILT=INCLUDE puts the tilt table first.
        number_reader numbers{text.substr(at)};
        if (tilt == "INCLUDE")
        {
            // The lamp-to-luminaire geometry, the pair count, the angles and
            // the factors: read and left out.
            double geometry = 0.0;
            std::size_t pairs = 0;
            std::vector<float> skipped;
            if (!numbers.next(geometry) || !numbers.next_count(pairs) || !numbers.next_floats(skipped, pairs * 2))
            {
                fail(error, name + ": its tilt table is cut short");
                return std::nullopt;
            }
        }

        double lamps = 0.0;
        double lumens = 0.0;
        double multiplier = 0.0;
        std::size_t vertical_count = 0;
        std::size_t horizontal_count = 0;
        double type = 0.0;
        double units = 0.0;
        double width = 0.0;
        double length = 0.0;
        double height = 0.0;
        double ballast = 0.0;
        double reserved = 0.0;
        double watts = 0.0;
        if (!numbers.next(lamps) || !numbers.next(lumens) || !numbers.next(multiplier) ||
            !numbers.next_count(vertical_count) || !numbers.next_count(horizontal_count) || !numbers.next(type) ||
            !numbers.next(units) || !numbers.next(width) || !numbers.next(length) || !numbers.next(height) ||
            !numbers.next(ballast) || !numbers.next(reserved) || !numbers.next(watts))
        {
            fail(error, name + ": its photometric header is cut short or malformed");
            return std::nullopt;
        }
        if (static_cast<int>(type) != k_type_c)
        {
            fail(error, name + ": photometric type " + std::to_string(static_cast<int>(type)) + ", not type C (1)");
            return std::nullopt;
        }
        if (vertical_count == 0 || horizontal_count == 0)
        {
            fail(error, name + ": it measures no angle");
            return std::nullopt;
        }

        ies_profile profile;
        profile.lumens_per_lamp = static_cast<float>(lumens);
        if (!numbers.next_floats(profile.vertical_angles, vertical_count) ||
            !numbers.next_floats(profile.horizontal_angles, horizontal_count) ||
            !numbers.next_floats(profile.candela, vertical_count * horizontal_count))
        {
            fail(error, name + ": its angles or candela values are cut short");
            return std::nullopt;
        }
        if (!ascending(profile.vertical_angles) || !ascending(profile.horizontal_angles))
        {
            fail(error, name + ": its angles are not ascending");
            return std::nullopt;
        }
        if (profile.vertical_angles.front() < 0.0f || profile.vertical_angles.back() > 180.0f ||
            profile.horizontal_angles.front() < 0.0f || profile.horizontal_angles.back() > 360.0f)
        {
            fail(error, name + ": an angle lies outside type C's ranges");
            return std::nullopt;
        }
        const float scale = static_cast<float>(multiplier);
        for (float& value : profile.candela)
        {
            value = std::max(value * scale, 0.0f);
            profile.peak_candela = std::max(profile.peak_candela, value);
        }
        return profile;
    }

    ies_table bake_ies_table(const ies_profile& profile)
    {
        ies_table table;
        table.peak_candela = profile.peak_candela;
        table.values.assign(static_cast<std::size_t>(table.width) * table.height, 0.0f);
        if (!(profile.peak_candela > 0.0f))
        {
            return table;
        }
        const float inverse_peak = 1.0f / profile.peak_candela;
        for (std::uint32_t row = 0; row < table.height; ++row)
        {
            const float vertical = 180.0f * static_cast<float>(row) / static_cast<float>(table.height - 1);
            for (std::uint32_t column = 0; column < table.width; ++column)
            {
                const float horizontal = 360.0f * static_cast<float>(column) / static_cast<float>(table.width);
                table.values[static_cast<std::size_t>(row) * table.width + column] =
                    std::clamp(profile.candela_at(vertical, horizontal) * inverse_peak, 0.0f, 1.0f);
            }
        }
        return table;
    }

    float sample_ies_table(const ies_table& table, float vertical_radians, float horizontal_radians)
    {
        if (table.width == 0 || table.height == 0 ||
            table.values.size() != static_cast<std::size_t>(table.width) * table.height)
        {
            return 0.0f;
        }
        constexpr float two_pi = 2.0f * std::numbers::pi_v<float>;
        const float x = horizontal_radians / two_pi * static_cast<float>(table.width);
        const float y =
            std::clamp(vertical_radians / std::numbers::pi_v<float>, 0.0f, 1.0f) * static_cast<float>(table.height - 1);
        const float x_floor = std::floor(x);
        const float y_floor = std::floor(y);
        const float fx = x - x_floor;
        const float fy = y - y_floor;
        const auto wrap = [&](float column)
        {
            const auto width = static_cast<int64_t>(table.width);
            int64_t c = static_cast<int64_t>(column) % width;
            return static_cast<std::size_t>(c < 0 ? c + width : c);
        };
        const std::size_t x0 = wrap(x_floor);
        const std::size_t x1 = wrap(x_floor + 1.0f);
        const auto y0 = static_cast<std::size_t>(y_floor);
        const std::size_t y1 = std::min<std::size_t>(y0 + 1, table.height - 1);
        const auto at = [&](std::size_t column, std::size_t row) { return table.values[row * table.width + column]; };
        const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * fx;
        const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * fx;
        return top + (bottom - top) * fy;
    }

    ies_direction
    ies_angles(const core::math::vec3& direction, const core::math::vec3& axis, const core::math::vec3& tangent)
    {
        const core::math::vec3 d = core::math::normalize(direction);
        const core::math::vec3 n = core::math::normalize(axis);
        const core::math::vec3 t = core::math::normalize(tangent - n * core::math::dot(tangent, n));
        const core::math::vec3 b = core::math::cross(n, t);
        ies_direction angles;
        angles.vertical = std::acos(std::clamp(core::math::dot(d, n), -1.0f, 1.0f));
        float horizontal = std::atan2(core::math::dot(d, b), core::math::dot(d, t));
        if (horizontal < 0.0f)
        {
            horizontal += 2.0f * std::numbers::pi_v<float>;
        }
        angles.horizontal = horizontal;
        return angles;
    }

    std::vector<std::byte> write_cooked_ies_table(const ies_table& table)
    {
        writer out;
        out.put(k_magic);
        out.put(cooked_ies_table_version);
        out.put(table.width);
        out.put(table.height);
        out.put(table.peak_candela);
        for (const float value : table.values)
        {
            out.put(value);
        }
        return std::move(out.bytes);
    }

    std::optional<ies_table> read_cooked_ies_table(std::span<const std::byte> bytes, std::string* error)
    {
        reader in{bytes};
        std::array<char, 4> magic{};
        std::uint32_t version = 0;
        if (!in.get(magic) || magic != k_magic)
        {
            fail(error, "not a cooked IES profile");
            return std::nullopt;
        }
        if (!in.get(version) || version != cooked_ies_table_version)
        {
            fail(error,
                 "a cooked IES profile of version " + std::to_string(version) + ", not " +
                     std::to_string(cooked_ies_table_version));
            return std::nullopt;
        }
        ies_table table;
        if (!in.get(table.width) || !in.get(table.height) || !in.get(table.peak_candela) ||
            table.width != ies_table_width || table.height != ies_table_height)
        {
            fail(error, "a cooked IES profile cut short or of another size");
            return std::nullopt;
        }
        table.values.resize(static_cast<std::size_t>(table.width) * table.height);
        for (float& value : table.values)
        {
            if (!in.get(value))
            {
                fail(error, "a cooked IES profile cut short");
                return std::nullopt;
            }
        }
        return table;
    }
} // namespace assets
