// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/stylesheet.hpp>

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <tuple>
#include <utility>

namespace rendering_engine::ui
{
    namespace
    {
        /** @brief A stylesheet that does not parse; the message says where and why. */
        struct parse_failure
        {
            std::string message;
        };

        [[noreturn]] void fail(const std::string& message)
        {
            throw parse_failure{message};
        }

        bool is_space(char c)
        {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
        }

        std::string_view trim(std::string_view text)
        {
            while (!text.empty() && is_space(text.front()))
            {
                text.remove_prefix(1);
            }
            while (!text.empty() && is_space(text.back()))
            {
                text.remove_suffix(1);
            }
            return text;
        }

        bool is_ident_char(char c)
        {
            return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '_';
        }

        // @p text with every C-style comment replaced by a space, so a comment separates tokens as whitespace does.
        std::string strip_comments(std::string_view text)
        {
            std::string out;
            out.reserve(text.size());
            for (std::size_t index = 0; index < text.size(); ++index)
            {
                if (text[index] == '/' && index + 1 < text.size() && text[index + 1] == '*')
                {
                    const std::size_t end = text.find("*/", index + 2);
                    if (end == std::string_view::npos)
                    {
                        fail("a comment is not closed");
                    }
                    out.push_back(' ');
                    index = end + 1;
                    continue;
                }
                out.push_back(text[index]);
            }
            return out;
        }

        // Splits @p text at each @p separator outside parentheses and quotes.
        std::vector<std::string_view> split_top_level(std::string_view text, char separator)
        {
            std::vector<std::string_view> parts;
            int depth = 0;
            char quote = 0;
            std::size_t start = 0;
            for (std::size_t index = 0; index < text.size(); ++index)
            {
                const char c = text[index];
                if (quote != 0)
                {
                    quote = c == quote ? 0 : quote;
                    continue;
                }
                if (c == '"' || c == '\'')
                {
                    quote = c;
                }
                else if (c == '(')
                {
                    ++depth;
                }
                else if (c == ')')
                {
                    --depth;
                }
                else if (c == separator && depth == 0)
                {
                    parts.push_back(text.substr(start, index - start));
                    start = index + 1;
                }
            }
            parts.push_back(text.substr(start));
            return parts;
        }

        std::string lower(std::string_view text)
        {
            std::string out{text};
            std::transform(out.begin(),
                           out.end(),
                           out.begin(),
                           [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
            return out;
        }

        std::optional<float> parse_number(std::string_view text)
        {
            text = trim(text);
            if (text.empty())
            {
                return std::nullopt;
            }
            // std::from_chars for float is not on every standard library the engine builds with; strtof on a copy is.
            const std::string copy{text};
            char* end = nullptr;
            const float value = std::strtof(copy.c_str(), &end);
            if (end != copy.c_str() + copy.size() || !std::isfinite(value))
            {
                return std::nullopt;
            }
            return value;
        }

        std::optional<float> parse_length(std::string_view text)
        {
            text = trim(text);
            if (text.size() > 2 && lower(text.substr(text.size() - 2)) == "px")
            {
                text.remove_suffix(2);
            }
            return parse_number(text);
        }

        // An angle in radians: degrees (deg), radians (rad) or turns (turn); a bare 0 is none.
        std::optional<float> parse_angle(std::string_view text)
        {
            text = trim(text);
            constexpr float pi = 3.14159265358979f;
            const std::string name = lower(text);
            const auto suffix = [&name](std::string_view unit)
            { return name.size() > unit.size() && name.compare(name.size() - unit.size(), unit.size(), unit) == 0; };
            if (suffix("deg"))
            {
                const std::optional<float> value = parse_number(text.substr(0, text.size() - 3));
                return value ? std::optional<float>{*value * pi / 180.0f} : std::nullopt;
            }
            if (suffix("rad"))
            {
                return parse_number(text.substr(0, text.size() - 3));
            }
            if (suffix("turn"))
            {
                const std::optional<float> value = parse_number(text.substr(0, text.size() - 4));
                return value ? std::optional<float>{*value * 2.0f * pi} : std::nullopt;
            }
            const std::optional<float> value = parse_number(text);
            return value && *value == 0.0f ? value : std::nullopt;
        }

        // A time in seconds: seconds (s) or milliseconds (ms), never negative.
        std::optional<float> parse_time(std::string_view text)
        {
            text = trim(text);
            const std::string name = lower(text);
            std::optional<float> value;
            if (name.size() > 2 && name.compare(name.size() - 2, 2, "ms") == 0)
            {
                value = parse_number(text.substr(0, text.size() - 2));
                value = value ? std::optional<float>{*value / 1000.0f} : std::nullopt;
            }
            else if (name.size() > 1 && name.back() == 's')
            {
                value = parse_number(text.substr(0, text.size() - 1));
            }
            return value && *value >= 0.0f ? value : std::nullopt;
        }

        // A transition's curve: CSS's names, or an engine curve's (out-back, in_out_sine).
        std::optional<core::math::easing> parse_easing(std::string_view text)
        {
            std::string name = lower(trim(text));
            if (name == "ease" || name == "ease-out")
            {
                return core::math::easing::out_cubic;
            }
            if (name == "ease-in")
            {
                return core::math::easing::in_cubic;
            }
            if (name == "ease-in-out")
            {
                return core::math::easing::in_out_cubic;
            }
            std::replace(name.begin(), name.end(), '-', '_');
            return core::math::easing_from_name(name);
        }

        std::vector<std::string_view> split_spaces(std::string_view text)
        {
            std::vector<std::string_view> parts;
            std::size_t index = 0;
            while (index < text.size())
            {
                while (index < text.size() && is_space(text[index]))
                {
                    ++index;
                }
                const std::size_t start = index;
                int depth = 0;
                while (index < text.size() && (depth > 0 || !is_space(text[index])))
                {
                    depth += text[index] == '(' ? 1 : text[index] == ')' ? -1 : 0;
                    ++index;
                }
                if (index > start)
                {
                    parts.push_back(text.substr(start, index - start));
                }
            }
            return parts;
        }

        std::optional<box_sides> parse_sides(std::string_view text)
        {
            const std::vector<std::string_view> parts = split_spaces(text);
            if (parts.empty() || parts.size() > 4)
            {
                return std::nullopt;
            }
            std::vector<float> values;
            for (const std::string_view part : parts)
            {
                const std::optional<float> value = parse_length(part);
                if (!value)
                {
                    return std::nullopt;
                }
                values.push_back(*value);
            }
            switch (values.size())
            {
            case 1:
                return box_sides{values[0], values[0], values[0], values[0]};
            case 2:
                return box_sides{values[0], values[1], values[0], values[1]};
            case 3:
                return box_sides{values[0], values[1], values[2], values[1]};
            default:
                return box_sides{values[0], values[1], values[2], values[3]};
            }
        }

        int hex_value(char c)
        {
            if (c >= '0' && c <= '9')
            {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f')
            {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F')
            {
                return c - 'A' + 10;
            }
            return -1;
        }

        std::uint8_t channel_byte(float value)
        {
            return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 255.0f)));
        }

        std::optional<assets::color> parse_color(std::string_view text)
        {
            text = trim(text);
            if (!text.empty() && text.front() == '#')
            {
                const std::string_view digits = text.substr(1);
                std::vector<int> values;
                for (const char c : digits)
                {
                    const int value = hex_value(c);
                    if (value < 0)
                    {
                        return std::nullopt;
                    }
                    values.push_back(value);
                }
                std::array<std::uint8_t, 4> channels{0, 0, 0, 255};
                if (values.size() == 3 || values.size() == 4)
                {
                    for (std::size_t index = 0; index < values.size(); ++index)
                    {
                        channels[index] = static_cast<std::uint8_t>(values[index] * 17);
                    }
                }
                else if (values.size() == 6 || values.size() == 8)
                {
                    for (std::size_t index = 0; index * 2 < values.size(); ++index)
                    {
                        channels[index] = static_cast<std::uint8_t>(values[index * 2] * 16 + values[index * 2 + 1]);
                    }
                }
                else
                {
                    return std::nullopt;
                }
                return assets::color{channels[0], channels[1], channels[2], channels[3]};
            }
            const std::string name = lower(text);
            if (name.starts_with("rgb(") || name.starts_with("rgba("))
            {
                const std::size_t open = name.find('(');
                if (name.back() != ')')
                {
                    return std::nullopt;
                }
                const std::vector<std::string_view> parts =
                    split_top_level(std::string_view{name}.substr(open + 1, name.size() - open - 2), ',');
                if (parts.size() != 3 && parts.size() != 4)
                {
                    return std::nullopt;
                }
                std::array<float, 4> values{0.0f, 0.0f, 0.0f, 1.0f};
                for (std::size_t index = 0; index < parts.size(); ++index)
                {
                    const std::optional<float> value = parse_number(parts[index]);
                    if (!value)
                    {
                        return std::nullopt;
                    }
                    values[index] = *value;
                }
                return assets::color{channel_byte(values[0]),
                                     channel_byte(values[1]),
                                     channel_byte(values[2]),
                                     channel_byte(std::clamp(values[3], 0.0f, 1.0f) * 255.0f)};
            }
            static constexpr std::pair<std::string_view, assets::color> named[] = {
                {"transparent", assets::color{0, 0, 0, 0}},
                {"black", assets::color{0, 0, 0, 255}},
                {"white", assets::color{255, 255, 255, 255}},
                {"red", assets::color{255, 0, 0, 255}},
                {"green", assets::color{0, 128, 0, 255}},
                {"blue", assets::color{0, 0, 255, 255}},
                {"yellow", assets::color{255, 255, 0, 255}},
                {"gray", assets::color{128, 128, 128, 255}},
                {"grey", assets::color{128, 128, 128, 255}},
            };
            for (const auto& [color_name, value] : named)
            {
                if (name == color_name)
                {
                    return value;
                }
            }
            return std::nullopt;
        }

        std::string unquote(std::string_view text)
        {
            text = trim(text);
            if (text.size() >= 2 && (text.front() == '"' || text.front() == '\'') && text.back() == text.front())
            {
                text = text.substr(1, text.size() - 2);
            }
            return std::string{text};
        }

        std::optional<std::string> parse_url(std::string_view text)
        {
            text = trim(text);
            if (lower(text) == "none")
            {
                return std::string{};
            }
            if (lower(text.substr(0, 4)) != "url(" || text.back() != ')')
            {
                return std::nullopt;
            }
            std::string path = unquote(text.substr(4, text.size() - 5));
            if (path.empty())
            {
                return std::nullopt;
            }
            return path;
        }

        // Where a colour stop's colour ends and its position starts: the last space outside parentheses.
        std::pair<std::string_view, std::string_view> split_stop(std::string_view text)
        {
            text = trim(text);
            int depth = 0;
            std::size_t cut = std::string_view::npos;
            for (std::size_t index = 0; index < text.size(); ++index)
            {
                const char c = text[index];
                depth += c == '(' ? 1 : (c == ')' ? -1 : 0);
                if (depth == 0 && is_space(c))
                {
                    cut = index;
                }
            }
            if (cut == std::string_view::npos)
            {
                return {text, std::string_view{}};
            }
            return {trim(text.substr(0, cut)), trim(text.substr(cut + 1))};
        }

        // A stop's position: a percentage, or a fraction.
        std::optional<float> parse_fraction(std::string_view text)
        {
            text = trim(text);
            if (!text.empty() && text.back() == '%')
            {
                const std::optional<float> percent = parse_number(text.substr(0, text.size() - 1));
                return percent ? std::optional<float>{*percent / 100.0f} : std::nullopt;
            }
            return parse_number(text);
        }

        // A position along an axis: a percentage, or a keyword (left, center, right; top, bottom).
        std::optional<float> parse_position(std::string_view text)
        {
            const std::string name = lower(trim(text));
            if (name == "left" || name == "top")
            {
                return 0.0f;
            }
            if (name == "center")
            {
                return 0.5f;
            }
            if (name == "right" || name == "bottom")
            {
                return 1.0f;
            }
            return parse_fraction(text);
        }

        // The stops' positions as CSS places them: the first at 0 and the last at 1 when unset, the unset ones
        // between spread evenly, and none before the one ahead of it.
        void place_stops(std::vector<std::optional<float>>& positions)
        {
            if (positions.empty())
            {
                return;
            }
            if (!positions.front())
            {
                positions.front() = 0.0f;
            }
            if (!positions.back())
            {
                positions.back() = std::max(1.0f, *positions.front());
            }
            float highest = *positions.front();
            for (std::optional<float>& position : positions)
            {
                if (position)
                {
                    highest = std::max(highest, *position);
                    position = highest;
                }
            }
            std::size_t index = 0;
            while (index < positions.size())
            {
                if (positions[index])
                {
                    ++index;
                    continue;
                }
                const std::size_t start = index - 1;
                std::size_t end = index;
                while (!positions[end])
                {
                    ++end;
                }
                const float from = *positions[start];
                const float to = *positions[end];
                for (std::size_t between = start + 1; between < end; ++between)
                {
                    positions[between] =
                        from + (to - from) * static_cast<float>(between - start) / static_cast<float>(end - start);
                }
                index = end;
            }
        }

        std::optional<style_gradient> parse_gradient(std::string_view text)
        {
            text = trim(text);
            const std::string name = lower(text);
            style_gradient gradient;
            std::size_t open = 0;
            if (name.starts_with("linear-gradient("))
            {
                gradient.kind = style_gradient::shape::linear;
                open = std::string_view{"linear-gradient("}.size();
            }
            else if (name.starts_with("radial-gradient("))
            {
                gradient.kind = style_gradient::shape::radial;
                open = std::string_view{"radial-gradient("}.size();
            }
            else
            {
                return std::nullopt;
            }
            if (name.back() != ')')
            {
                return std::nullopt;
            }
            std::vector<std::string_view> parts = split_top_level(text.substr(open, text.size() - open - 1), ',');
            if (parts.empty())
            {
                return std::nullopt;
            }
            constexpr float pi = 3.14159265358979f;
            // A first part that is no colour stop sets the gradient's direction or its shape and centre.
            const std::string first = lower(trim(parts.front()));
            bool has_setup = false;
            if (gradient.kind == style_gradient::shape::linear)
            {
                if (first.starts_with("to "))
                {
                    const std::vector<std::string_view> sides = split_spaces(std::string_view{first}.substr(3));
                    float x = 0.0f;
                    float y = 0.0f;
                    for (const std::string_view side : sides)
                    {
                        x += side == "right" ? 1.0f : (side == "left" ? -1.0f : 0.0f);
                        y += side == "bottom" ? 1.0f : (side == "top" ? -1.0f : 0.0f);
                        if (side != "right" && side != "left" && side != "top" && side != "bottom")
                        {
                            return std::nullopt;
                        }
                    }
                    if (sides.empty() || sides.size() > 2 || (x == 0.0f && y == 0.0f))
                    {
                        return std::nullopt;
                    }
                    // A corner is taken as the diagonal at 45 degrees, whatever the box's proportions.
                    gradient.angle = std::atan2(x, -y);
                    has_setup = true;
                }
                else if (const std::optional<float> angle = parse_angle(first))
                {
                    gradient.angle = *angle;
                    has_setup = true;
                }
                if (gradient.angle < 0.0f)
                {
                    gradient.angle += 2.0f * pi;
                }
            }
            else
            {
                std::vector<std::string_view> words = split_spaces(first);
                std::size_t index = 0;
                if (index < words.size() && (words[index] == "circle" || words[index] == "ellipse"))
                {
                    gradient.circle = words[index] == "circle";
                    ++index;
                    has_setup = true;
                }
                if (index < words.size() && words[index] == "at")
                {
                    if (index + 1 >= words.size() || index + 3 < words.size())
                    {
                        return std::nullopt;
                    }
                    const std::optional<float> x = parse_position(words[index + 1]);
                    const std::optional<float> y =
                        index + 2 < words.size() ? parse_position(words[index + 2]) : std::optional<float>{0.5f};
                    if (!x || !y)
                    {
                        return std::nullopt;
                    }
                    gradient.center_x = *x;
                    gradient.center_y = *y;
                    index = words.size();
                    has_setup = true;
                }
                if (has_setup && index != words.size())
                {
                    return std::nullopt;
                }
            }
            if (has_setup)
            {
                parts.erase(parts.begin());
            }
            if (parts.size() < 2)
            {
                return std::nullopt;
            }
            std::vector<std::optional<float>> positions;
            for (const std::string_view part : parts)
            {
                const auto [color_text, position_text] = split_stop(part);
                const std::optional<assets::color> color = parse_color(color_text);
                if (!color)
                {
                    return std::nullopt;
                }
                std::optional<float> position;
                if (!position_text.empty())
                {
                    position = parse_fraction(position_text);
                    if (!position)
                    {
                        return std::nullopt;
                    }
                }
                gradient.stops.push_back(gradient_stop{*color, 0.0f});
                positions.push_back(position);
            }
            place_stops(positions);
            for (std::size_t index = 0; index < positions.size(); ++index)
            {
                gradient.stops[index].position = *positions[index];
            }
            return gradient;
        }

        std::optional<style_length> parse_style_length(std::string_view text, bool allow_auto)
        {
            text = trim(text);
            if (allow_auto && lower(text) == "auto")
            {
                return style_length::automatic();
            }
            if (!text.empty() && text.back() == '%')
            {
                const std::optional<float> number = parse_number(text.substr(0, text.size() - 1));
                return number ? std::optional<style_length>{style_length::percent(*number)} : std::nullopt;
            }
            const std::optional<float> length = parse_length(text);
            return length ? std::optional<style_length>{style_length::points(*length)} : std::nullopt;
        }

        template<typename E>
        std::optional<E> parse_keyword(std::string_view text,
                                       std::initializer_list<std::pair<std::string_view, E>> words)
        {
            const std::string name = lower(trim(text));
            for (const auto& [word, value] : words)
            {
                if (name == word)
                {
                    return value;
                }
            }
            return std::nullopt;
        }

        std::optional<flex_align> parse_align(std::string_view text)
        {
            return parse_keyword<flex_align>(text,
                                             {{"auto", flex_align::automatic},
                                              {"flex-start", flex_align::flex_start},
                                              {"start", flex_align::flex_start},
                                              {"center", flex_align::center},
                                              {"flex-end", flex_align::flex_end},
                                              {"end", flex_align::flex_end},
                                              {"stretch", flex_align::stretch},
                                              {"baseline", flex_align::baseline},
                                              {"space-between", flex_align::space_between},
                                              {"space-around", flex_align::space_around},
                                              {"space-evenly", flex_align::space_evenly}});
        }

        // A setter of a field of computed_style from a value its parser reads.
        template<typename T, typename Parse>
        bool set_field(T& field, std::string_view value, Parse parse)
        {
            const auto parsed = parse(value);
            if (!parsed)
            {
                return false;
            }
            field = *parsed;
            return true;
        }

        // A fraction of a box: a number, or a percentage of it.
        std::optional<float> parse_fraction_of_box(std::string_view text)
        {
            text = trim(text);
            if (!text.empty() && text.back() == '%')
            {
                const std::optional<float> percent = parse_number(text.substr(0, text.size() - 1));
                return percent ? std::optional<float>{*percent / 100.0f} : std::nullopt;
            }
            return parse_number(text);
        }

        // A shape's points: "x y, x y, ...", each a fraction of the box.
        std::optional<std::vector<core::math::vec2>> parse_shape_points(std::string_view text)
        {
            std::vector<core::math::vec2> points;
            if (lower(trim(text)) == "none")
            {
                return points;
            }
            for (const std::string_view item : split_top_level(text, ','))
            {
                const std::vector<std::string_view> parts = split_spaces(item);
                if (parts.size() != 2)
                {
                    return std::nullopt;
                }
                const std::optional<float> x = parse_fraction_of_box(parts[0]);
                const std::optional<float> y = parse_fraction_of_box(parts[1]);
                if (!x || !y)
                {
                    return std::nullopt;
                }
                points.push_back(core::math::vec2{*x, *y});
            }
            return points;
        }

        // A box-shadow or text-shadow list, or none (an empty list); @p box allows inset and a spread.
        std::optional<std::vector<style_shadow>> parse_shadows(std::string_view text, bool box)
        {
            std::vector<style_shadow> shadows;
            if (lower(trim(text)) == "none")
            {
                return shadows;
            }
            for (const std::string_view item : split_top_level(text, ','))
            {
                style_shadow shadow;
                std::vector<float> lengths;
                bool colored = false;
                for (const std::string_view part : split_spaces(item))
                {
                    if (box && lower(part) == "inset" && !shadow.inset)
                    {
                        shadow.inset = true;
                    }
                    else if (const std::optional<float> length = parse_length(part))
                    {
                        lengths.push_back(*length);
                    }
                    else if (const std::optional<assets::color> color = parse_color(part); color && !colored)
                    {
                        shadow.color = *color;
                        colored = true;
                    }
                    else
                    {
                        return std::nullopt;
                    }
                }
                if (lengths.size() < 2 || lengths.size() > (box ? 4u : 3u) || (lengths.size() > 2 && lengths[2] < 0.0f))
                {
                    return std::nullopt;
                }
                shadow.offset_x = lengths[0];
                shadow.offset_y = lengths[1];
                shadow.blur = lengths.size() > 2 ? lengths[2] : 0.0f;
                shadow.spread = lengths.size() > 3 ? lengths[3] : 0.0f;
                shadows.push_back(shadow);
            }
            return shadows;
        }

        // Applies @p value (variables resolved) to the property @p property of @p style; false when the property
        // does not take it.
        using property_setter = std::function<bool(computed_style&, std::string_view)>;

        struct property_entry
        {
            std::string_view name;
            property_setter set;
        };

        const std::vector<property_entry>& properties()
        {
            static const std::vector<property_entry> entries = {
                {"background-color",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<assets::color> color = parse_color(value);
                     style.background_color = color ? color : style.background_color;
                     return color.has_value();
                 }},
                {"background-image",
                 [](computed_style& style, std::string_view value)
                 {
                     // An image or a gradient, each in place of the other.
                     if (std::optional<style_gradient> gradient = parse_gradient(value))
                     {
                         style.background_gradient = std::move(gradient);
                         style.background_image.clear();
                         return true;
                     }
                     const std::optional<std::string> path = parse_url(value);
                     if (path)
                     {
                         style.background_image = *path;
                         style.background_gradient.reset();
                     }
                     return path.has_value();
                 }},
                {"border-image",
                 [](computed_style& style, std::string_view value)
                 {
                     if (lower(trim(value)) == "none")
                     {
                         style.border_gradient.reset();
                         return true;
                     }
                     std::optional<style_gradient> gradient = parse_gradient(value);
                     const bool read = gradient.has_value();
                     style.border_gradient = read ? std::move(gradient) : style.border_gradient;
                     return read;
                 }},
                {"text-gradient",
                 [](computed_style& style, std::string_view value)
                 {
                     if (lower(trim(value)) == "none")
                     {
                         style.text_gradient.reset();
                         return true;
                     }
                     std::optional<style_gradient> gradient = parse_gradient(value);
                     const bool read = gradient.has_value();
                     style.text_gradient = read ? std::move(gradient) : style.text_gradient;
                     return read;
                 }},
                {"backdrop-filter",
                 [](computed_style& style, std::string_view value)
                 {
                     // blur(<length>), or none.
                     const std::string text = lower(trim(value));
                     if (text == "none")
                     {
                         style.backdrop_blur = 0.0f;
                         return true;
                     }
                     if (text.size() < 6 || text.rfind("blur(", 0) != 0 || text.back() != ')')
                     {
                         return false;
                     }
                     const std::optional<float> length =
                         parse_length(std::string_view{text}.substr(5, text.size() - 6));
                     if (!length || *length < 0.0f)
                     {
                         return false;
                     }
                     style.backdrop_blur = *length;
                     return true;
                 }},
                {"mask",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::string name = lower(trim(value));
                     if (name != "none" && name != "shape")
                     {
                         return false;
                     }
                     style.mask = name == "shape";
                     return true;
                 }},
                {"mask-image",
                 [](computed_style& style, std::string_view value)
                 {
                     if (lower(trim(value)) == "none")
                     {
                         style.mask_image.clear();
                         return true;
                     }
                     const std::optional<std::string> path = parse_url(value);
                     style.mask_image = path ? *path : style.mask_image;
                     return path.has_value();
                 }},
                {"shape",
                 [](computed_style& style, std::string_view value)
                 {
                     using kind = style_shape::shape_kind;
                     static constexpr std::array<std::pair<std::string_view, kind>, 6> names = {
                         std::pair{"none", kind::none},
                         std::pair{"rect", kind::rect},
                         std::pair{"ellipse", kind::ellipse},
                         std::pair{"arc", kind::arc},
                         std::pair{"line", kind::line},
                         std::pair{"polygon", kind::polygon}};
                     const std::string name = lower(trim(value));
                     for (const auto& [text, shape] : names)
                     {
                         if (name == text)
                         {
                             style.shape.kind = shape;
                             return true;
                         }
                     }
                     return false;
                 }},
                {"shape-points",
                 [](computed_style& style, std::string_view value)
                 {
                     std::optional<std::vector<core::math::vec2>> points = parse_shape_points(value);
                     style.shape.points = points ? std::move(*points) : style.shape.points;
                     return points.has_value();
                 }},
                {"arc-start",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.shape.arc_start, value, parse_angle); }},
                {"arc-sweep",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.shape.arc_sweep, value, parse_angle); }},
                {"shape-value",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<float> number = parse_fraction_of_box(value);
                     style.shape.value = number ? std::clamp(*number, 0.0f, 1.0f) : style.shape.value;
                     return number.has_value();
                 }},
                {"stroke-linecap",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::string name = lower(trim(value));
                     using cap = style_shape::line_cap;
                     const std::optional<cap> read = name == "butt"     ? std::optional<cap>{cap::butt}
                                                     : name == "round"  ? std::optional<cap>{cap::round}
                                                     : name == "square" ? std::optional<cap>{cap::square}
                                                                        : std::nullopt;
                     style.shape.cap = read.value_or(style.shape.cap);
                     return read.has_value();
                 }},
                {"box-shadow",
                 [](computed_style& style, std::string_view value)
                 {
                     std::optional<std::vector<style_shadow>> shadows = parse_shadows(value, true);
                     style.box_shadows = shadows ? std::move(*shadows) : style.box_shadows;
                     return shadows.has_value();
                 }},
                {"text-shadow",
                 [](computed_style& style, std::string_view value)
                 {
                     std::optional<std::vector<style_shadow>> shadows = parse_shadows(value, false);
                     style.text_shadows = shadows ? std::move(*shadows) : style.text_shadows;
                     return shadows.has_value();
                 }},
                {"text-outline",
                 [](computed_style& style, std::string_view value)
                 {
                     // <width> [<color>], or none.
                     if (lower(trim(value)) == "none")
                     {
                         style.text_outline_width = 0.0f;
                         return true;
                     }
                     const std::vector<std::string_view> parts = split_spaces(value);
                     if (parts.empty() || parts.size() > 2)
                     {
                         return false;
                     }
                     const std::optional<float> width = parse_length(parts[0]);
                     const std::optional<assets::color> color =
                         parts.size() > 1 ? parse_color(parts[1])
                                          : std::optional<assets::color>{style.text_outline_color};
                     if (!width || *width < 0.0f || !color)
                     {
                         return false;
                     }
                     style.text_outline_width = *width;
                     style.text_outline_color = *color;
                     return true;
                 }},
                {"background-slice",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<box_sides> sides = parse_sides(value);
                     style.background_slice = sides ? *sides : style.background_slice;
                     return sides.has_value();
                 }},
                {"background-tint",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<assets::color> color = parse_color(value);
                     style.background_tint = color ? *color : style.background_tint;
                     return color.has_value();
                 }},
                {"border-width",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<float> length = parse_length(value);
                     style.border_width = length ? std::max(*length, 0.0f) : style.border_width;
                     return length.has_value();
                 }},
                {"border-color",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<assets::color> color = parse_color(value);
                     style.border_color = color ? color : style.border_color;
                     return color.has_value();
                 }},
                {"border-radius",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<float> length = parse_length(value);
                     style.border_radius = length ? std::max(*length, 0.0f) : style.border_radius;
                     return length.has_value();
                 }},
                {"padding",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<box_sides> sides = parse_sides(value);
                     style.padding = sides ? *sides : style.padding;
                     return sides.has_value();
                 }},
                {"opacity",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<float> number = parse_number(value);
                     style.opacity = number ? std::clamp(*number, 0.0f, 1.0f) : style.opacity;
                     return number.has_value();
                 }},
                {"color",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<assets::color> color = parse_color(value);
                     style.color = color ? *color : style.color;
                     return color.has_value();
                 }},
                {"font",
                 [](computed_style& style, std::string_view value)
                 {
                     style.font = unquote(value);
                     return true;
                 }},
                {"font-family",
                 [](computed_style& style, std::string_view value)
                 {
                     style.font = unquote(value);
                     return true;
                 }},
                {"font-bold",
                 [](computed_style& style, std::string_view value)
                 {
                     style.font_bold = unquote(value);
                     return true;
                 }},
                {"font-italic",
                 [](computed_style& style, std::string_view value)
                 {
                     style.font_italic = unquote(value);
                     return true;
                 }},
                {"font-bold-italic",
                 [](computed_style& style, std::string_view value)
                 {
                     style.font_bold_italic = unquote(value);
                     return true;
                 }},
                {"nav-up",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::string name = unquote(value);
                     if (name.size() < 2 || name.front() != '#')
                     {
                         return false;
                     }
                     style.nav_up = name.substr(1);
                     return true;
                 }},
                {"nav-down",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::string name = unquote(value);
                     if (name.size() < 2 || name.front() != '#')
                     {
                         return false;
                     }
                     style.nav_down = name.substr(1);
                     return true;
                 }},
                {"nav-left",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::string name = unquote(value);
                     if (name.size() < 2 || name.front() != '#')
                     {
                         return false;
                     }
                     style.nav_left = name.substr(1);
                     return true;
                 }},
                {"nav-right",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::string name = unquote(value);
                     if (name.size() < 2 || name.front() != '#')
                     {
                         return false;
                     }
                     style.nav_right = name.substr(1);
                     return true;
                 }},
                {"icon-atlas",
                 [](computed_style& style, std::string_view value)
                 {
                     style.icon_atlas = unquote(value);
                     return true;
                 }},
                {"text-overflow",
                 [](computed_style& style, std::string_view value)
                 {
                     return set_field(style.text_ellipsis,
                                      value,
                                      [](std::string_view text)
                                      { return parse_keyword<bool>(text, {{"clip", false}, {"ellipsis", true}}); });
                 }},
                {"font-size",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<float> length = parse_length(value);
                     const bool valid = length && *length > 0.0f;
                     style.font_size = valid ? *length : style.font_size;
                     return valid;
                 }},
                {"display",
                 [](computed_style& style, std::string_view value)
                 {
                     return set_field(style.display,
                                      value,
                                      [](std::string_view text)
                                      {
                                          return parse_keyword<display_mode>(text,
                                                                             {{"block", display_mode::block},
                                                                              {"flex", display_mode::flex},
                                                                              {"grid", display_mode::grid}});
                                      });
                 }},
                {"flex-direction",
                 [](computed_style& style, std::string_view value)
                 {
                     return set_field(style.direction,
                                      value,
                                      [](std::string_view text)
                                      {
                                          return parse_keyword<flex_direction>(
                                              text,
                                              {{"row", flex_direction::row},
                                               {"row-reverse", flex_direction::row_reverse},
                                               {"column", flex_direction::column},
                                               {"column-reverse", flex_direction::column_reverse}});
                                      });
                 }},
                {"flex-wrap",
                 [](computed_style& style, std::string_view value)
                 {
                     return set_field(style.wrap,
                                      value,
                                      [](std::string_view text)
                                      {
                                          return parse_keyword<flex_wrap>(text,
                                                                          {{"nowrap", flex_wrap::no_wrap},
                                                                           {"wrap", flex_wrap::wrap},
                                                                           {"wrap-reverse", flex_wrap::wrap_reverse}});
                                      });
                 }},
                {"justify-content",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.justify_content, value, parse_align); }},
                {"align-items",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.align_items, value, parse_align); }},
                {"align-self",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.align_self, value, parse_align); }},
                {"align-content",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.align_content, value, parse_align); }},
                {"flex-grow",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.grow, value, parse_number); }},
                {"flex-shrink",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.shrink, value, parse_number); }},
                {"flex-basis",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.basis, value, [](std::string_view text) { return parse_style_length(text, true); });
                 }},
                {"gap",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::vector<std::string_view> parts = split_spaces(value);
                     if (parts.empty() || parts.size() > 2)
                     {
                         return false;
                     }
                     const std::optional<float> row = parse_length(parts[0]);
                     const std::optional<float> column = parse_length(parts.back());
                     if (!row || !column)
                     {
                         return false;
                     }
                     style.row_gap = *row;
                     style.column_gap = *column;
                     return true;
                 }},
                {"row-gap",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.row_gap, value, parse_length); }},
                {"column-gap",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.column_gap, value, parse_length); }},
                {"margin",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.margin, value, parse_sides); }},
                {"width",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.width, value, [](std::string_view text) { return parse_style_length(text, true); });
                 }},
                {"height",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.height, value, [](std::string_view text) { return parse_style_length(text, true); });
                 }},
                {"min-width",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.min_width, value, [](std::string_view text) { return parse_style_length(text, false); });
                 }},
                {"min-height",
                 [](computed_style& style, std::string_view value) {
                     return set_field(style.min_height,
                                      value,
                                      [](std::string_view text) { return parse_style_length(text, false); });
                 }},
                {"max-width",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.max_width, value, [](std::string_view text) { return parse_style_length(text, false); });
                 }},
                {"max-height",
                 [](computed_style& style, std::string_view value) {
                     return set_field(style.max_height,
                                      value,
                                      [](std::string_view text) { return parse_style_length(text, false); });
                 }},
                {"position",
                 [](computed_style& style, std::string_view value)
                 {
                     return set_field(style.position,
                                      value,
                                      [](std::string_view text)
                                      {
                                          return parse_keyword<position_mode>(text,
                                                                              {{"relative", position_mode::relative},
                                                                               {"absolute", position_mode::absolute}});
                                      });
                 }},
                {"left",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.left, value, [](std::string_view text) { return parse_style_length(text, false); });
                 }},
                {"top",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.top, value, [](std::string_view text) { return parse_style_length(text, false); });
                 }},
                {"right",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.right, value, [](std::string_view text) { return parse_style_length(text, false); });
                 }},
                {"bottom",
                 [](computed_style& style, std::string_view value) {
                     return set_field(
                         style.bottom, value, [](std::string_view text) { return parse_style_length(text, false); });
                 }},
                {"aspect-ratio",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::vector<std::string_view> parts = split_top_level(value, '/');
                     if (parts.size() > 2)
                     {
                         return false;
                     }
                     const std::optional<float> width = parse_number(parts[0]);
                     const std::optional<float> height =
                         parts.size() == 2 ? parse_number(parts[1]) : std::optional<float>{1.0f};
                     if (!width || !height || !(*width > 0.0f) || !(*height > 0.0f))
                     {
                         return false;
                     }
                     style.aspect_ratio = *width / *height;
                     return true;
                 }},
                {"grid-columns",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::optional<float> count = parse_number(value);
                     if (!count || *count < 1.0f || *count != std::floor(*count))
                     {
                         return false;
                     }
                     style.grid_columns = static_cast<int>(*count);
                     return true;
                 }},
                {"grid-min-column-width",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.grid_min_column_width, value, parse_length); }},
                {"safe-area",
                 [](computed_style& style, std::string_view value)
                 {
                     return set_field(style.safe_area,
                                      value,
                                      [](std::string_view text)
                                      { return parse_keyword<bool>(text, {{"true", true}, {"false", false}}); });
                 }},
                {"white-space",
                 [](computed_style& style, std::string_view value)
                 {
                     return set_field(style.text_wrap,
                                      value,
                                      [](std::string_view text)
                                      { return parse_keyword<bool>(text, {{"normal", true}, {"nowrap", false}}); });
                 }},
                {"translate",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::vector<std::string_view> parts = split_spaces(value);
                     if (parts.empty() || parts.size() > 2)
                     {
                         return false;
                     }
                     const std::optional<float> x = parse_length(parts[0]);
                     const std::optional<float> y =
                         parts.size() > 1 ? parse_length(parts[1]) : std::optional<float>{0.0f};
                     if (!x || !y)
                     {
                         return false;
                     }
                     style.translate_x = *x;
                     style.translate_y = *y;
                     return true;
                 }},
                {"scale",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::vector<std::string_view> parts = split_spaces(value);
                     if (parts.empty() || parts.size() > 2)
                     {
                         return false;
                     }
                     const std::optional<float> x = parse_number(parts[0]);
                     const std::optional<float> y = parts.size() > 1 ? parse_number(parts[1]) : x;
                     if (!x || !y)
                     {
                         return false;
                     }
                     style.scale_x = *x;
                     style.scale_y = *y;
                     return true;
                 }},
                {"rotate",
                 [](computed_style& style, std::string_view value)
                 { return set_field(style.rotate, value, parse_angle); }},
                {"transition",
                 [](computed_style& style, std::string_view value)
                 {
                     std::vector<style_transition> transitions;
                     std::size_t start = 0;
                     while (start <= value.size())
                     {
                         const std::size_t comma = value.find(',', start);
                         const std::string_view item = value.substr(
                             start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
                         const std::vector<std::string_view> parts = split_spaces(item);
                         if (parts.size() < 2 || parts.size() > 4)
                         {
                             return false;
                         }
                         style_transition transition;
                         transition.property = lower(parts[0]);
                         const auto names = transitioned_properties();
                         if (transition.property != "all" && transition.property != "transform" &&
                             std::find(names.begin(), names.end(), transition.property) == names.end())
                         {
                             return false;
                         }
                         const std::optional<float> duration = parse_time(parts[1]);
                         if (!duration)
                         {
                             return false;
                         }
                         transition.duration = *duration;
                         // A curve and a delay follow in either order, as CSS reads them.
                         for (std::size_t index = 2; index < parts.size(); ++index)
                         {
                             if (const std::optional<float> delay = parse_time(parts[index]))
                             {
                                 transition.delay = *delay;
                             }
                             else if (const std::optional<core::math::easing> curve = parse_easing(parts[index]))
                             {
                                 transition.curve = *curve;
                             }
                             else
                             {
                                 return false;
                             }
                         }
                         transitions.push_back(std::move(transition));
                         if (comma == std::string_view::npos)
                         {
                             break;
                         }
                         start = comma + 1;
                     }
                     style.transitions = std::move(transitions);
                     return true;
                 }},
                {"visibility",
                 [](computed_style& style, std::string_view value)
                 {
                     const std::string name = lower(trim(value));
                     if (name != "visible" && name != "hidden")
                     {
                         return false;
                     }
                     style.visible = name == "visible";
                     return true;
                 }},
            };
            return entries;
        }

        const property_entry* find_property(std::string_view name)
        {
            for (const property_entry& entry : properties())
            {
                if (entry.name == name)
                {
                    return &entry;
                }
            }
            return nullptr;
        }

        using variable_map = std::map<std::string, std::string>;

        // @p value with every var() replaced by its variable's value (or the fallback); nothing when one has
        // neither or the references nest too deep (a variable naming itself).
        std::optional<std::string> resolve_variables(std::string_view value, const variable_map& variables, int depth)
        {
            if (depth > 16)
            {
                return std::nullopt;
            }
            std::string out;
            std::size_t index = 0;
            while (index < value.size())
            {
                const std::size_t found = value.find("var(", index);
                if (found == std::string_view::npos)
                {
                    out.append(value.substr(index));
                    break;
                }
                out.append(value.substr(index, found - index));
                int level = 1;
                std::size_t close = found + 4;
                for (; close < value.size() && level > 0; ++close)
                {
                    level += value[close] == '(' ? 1 : value[close] == ')' ? -1 : 0;
                }
                if (level != 0)
                {
                    return std::nullopt;
                }
                const std::string_view inside = value.substr(found + 4, close - found - 5);
                const std::size_t comma = inside.find(',');
                const std::string name{trim(inside.substr(0, comma))};
                std::optional<std::string> replaced;
                if (const auto variable = variables.find(name); variable != variables.end())
                {
                    replaced = resolve_variables(variable->second, variables, depth + 1);
                }
                else if (comma != std::string_view::npos)
                {
                    replaced = resolve_variables(trim(inside.substr(comma + 1)), variables, depth + 1);
                }
                if (!replaced)
                {
                    return std::nullopt;
                }
                out.append(*replaced);
                index = close;
            }
            return out;
        }

        void check_value(const std::string& property, const std::string& value, const std::string& where)
        {
            if (value.empty())
            {
                fail(where + ": '" + property + "' has no value");
            }
            if (property.starts_with("--") || value.find("var(") != std::string::npos)
            {
                return;
            }
            const property_entry* entry = find_property(property);
            computed_style scratch;
            if (entry == nullptr || !entry->set(scratch, value))
            {
                fail(where + ": '" + value + "' is not a value '" + property + "' takes");
            }
        }

        std::vector<declaration> read_declarations(std::string_view block, const std::string& where)
        {
            std::vector<declaration> out;
            for (const std::string_view part : split_top_level(block, ';'))
            {
                const std::string_view item = trim(part);
                if (item.empty())
                {
                    continue;
                }
                const std::size_t colon = item.find(':');
                if (colon == std::string_view::npos)
                {
                    fail(where + ": '" + std::string{item} + "' is not 'property: value'");
                }
                declaration entry;
                entry.property = std::string{trim(item.substr(0, colon))};
                entry.value = std::string{trim(item.substr(colon + 1))};
                if (!entry.property.starts_with("--"))
                {
                    entry.property = lower(entry.property);
                    if (!is_style_property(entry.property))
                    {
                        fail(where + ": unknown property '" + entry.property + "'");
                    }
                }
                check_value(entry.property, entry.value, where);
                out.push_back(std::move(entry));
            }
            return out;
        }

        compound_selector read_compound(std::string_view text, const std::string& where)
        {
            compound_selector out;
            std::size_t index = 0;
            const auto ident = [&]()
            {
                const std::size_t start = index;
                while (index < text.size() && is_ident_char(text[index]))
                {
                    ++index;
                }
                if (index == start)
                {
                    fail(where + ": '" + std::string{text} + "' is not a selector");
                }
                return std::string{text.substr(start, index - start)};
            };
            if (index < text.size() && text[index] == '*')
            {
                ++index;
            }
            else if (index < text.size() && is_ident_char(text[index]))
            {
                out.type = ident();
            }
            while (index < text.size())
            {
                const char marker = text[index++];
                if (marker == '.')
                {
                    out.classes.push_back(ident());
                }
                else if (marker == '#')
                {
                    if (!out.name.empty())
                    {
                        fail(where + ": '" + std::string{text} + "' names two widgets");
                    }
                    out.name = ident();
                }
                else if (marker == ':')
                {
                    const std::string state = ident();
                    const std::optional<state_flags> flag = state_from_name(state);
                    if (!flag)
                    {
                        std::string message = where;
                        message += ": ':";
                        message += state;
                        message += "' is not a state (hover, pressed, focus, disabled, selected); ':root' stands alone";
                        fail(message);
                    }
                    out.states |= *flag;
                }
                else
                {
                    fail(where + ": '" + std::string{text} + "' is not a selector");
                }
            }
            return out;
        }

        selector read_selector(std::string_view text, const std::string& where)
        {
            selector out;
            bool child = false;
            std::size_t index = 0;
            while (index < text.size())
            {
                if (is_space(text[index]))
                {
                    ++index;
                    continue;
                }
                if (text[index] == '>')
                {
                    if (out.compounds.empty() || child)
                    {
                        fail(where + ": '>' joins two compound selectors");
                    }
                    child = true;
                    ++index;
                    continue;
                }
                const std::size_t start = index;
                while (index < text.size() && !is_space(text[index]) && text[index] != '>')
                {
                    ++index;
                }
                compound_selector compound = read_compound(text.substr(start, index - start), where);
                compound.child_of_previous = child;
                child = false;
                out.compounds.push_back(std::move(compound));
            }
            if (out.compounds.empty() || child)
            {
                fail(where + ": a selector is missing");
            }
            return out;
        }

        bool compound_matches(const compound_selector& compound, const style_node& node)
        {
            if (!compound.type.empty() && compound.type != node.type)
            {
                return false;
            }
            if (!compound.name.empty() && compound.name != node.name)
            {
                return false;
            }
            if ((node.states & compound.states) != compound.states)
            {
                return false;
            }
            for (const std::string& wanted : compound.classes)
            {
                if (std::find(node.classes.begin(), node.classes.end(), wanted) == node.classes.end())
                {
                    return false;
                }
            }
            return true;
        }

        // Whether compounds [0, @p count) match with compound @p count - 1 on @p nodes[@p index].
        bool matches_from(const selector& sel, std::size_t count, std::span<const style_node> nodes, std::size_t index)
        {
            const compound_selector& last = sel.compounds[count - 1];
            if (!compound_matches(last, nodes[index]))
            {
                return false;
            }
            if (count == 1)
            {
                return true;
            }
            std::size_t ancestor = nodes[index].parent;
            while (ancestor != style_node::npos)
            {
                if (matches_from(sel, count - 1, nodes, ancestor))
                {
                    return true;
                }
                if (last.child_of_previous)
                {
                    return false;
                }
                ancestor = nodes[ancestor].parent;
            }
            return false;
        }

        std::string write_selector(const selector& sel)
        {
            std::string out;
            for (const compound_selector& compound : sel.compounds)
            {
                if (!out.empty())
                {
                    out += compound.child_of_previous ? " > " : " ";
                }
                std::string part = compound.type;
                if (!compound.name.empty())
                {
                    part += "#" + compound.name;
                }
                for (const std::string& name : compound.classes)
                {
                    part += "." + name;
                }
                for (const std::string_view state : {"hover", "pressed", "focus", "disabled", "selected"})
                {
                    if ((compound.states & *state_from_name(state)) != 0)
                    {
                        part += ":" + std::string{state};
                    }
                }
                out += part.empty() ? "*" : part;
            }
            return out;
        }
    } // namespace

    std::optional<state_flags> state_from_name(std::string_view name)
    {
        if (name == "hover")
        {
            return widget_state::hover;
        }
        if (name == "pressed" || name == "active")
        {
            return widget_state::pressed;
        }
        if (name == "focus")
        {
            return widget_state::focus;
        }
        if (name == "disabled")
        {
            return widget_state::disabled;
        }
        if (name == "selected" || name == "checked")
        {
            return widget_state::selected;
        }
        return std::nullopt;
    }

    std::array<int, 3> selector::specificity() const
    {
        std::array<int, 3> out{0, 0, 0};
        for (const compound_selector& compound : compounds)
        {
            out[0] += compound.name.empty() ? 0 : 1;
            out[1] += static_cast<int>(compound.classes.size()) + std::popcount(compound.states);
            out[2] += compound.type.empty() ? 0 : 1;
        }
        return out;
    }

    bool operator==(const computed_style& a, const computed_style& b)
    {
        const auto same = [](const assets::color& x, const assets::color& y)
        { return x.r == y.r && x.g == y.g && x.b == y.b && x.a == y.a; };
        const auto same_optional = [&same](const std::optional<assets::color>& x, const std::optional<assets::color>& y)
        { return x.has_value() == y.has_value() && (!x || same(*x, *y)); };
        return same_optional(a.background_color, b.background_color) && a.background_image == b.background_image &&
               a.background_slice == b.background_slice && same(a.background_tint, b.background_tint) &&
               a.border_width == b.border_width && same_optional(a.border_color, b.border_color) &&
               a.border_radius == b.border_radius && a.padding == b.padding && a.opacity == b.opacity &&
               a.effective_opacity == b.effective_opacity && same(a.color, b.color) && a.font == b.font &&
               a.font_size == b.font_size && a.visible == b.visible && a.display == b.display &&
               a.direction == b.direction && a.wrap == b.wrap && a.justify_content == b.justify_content &&
               a.align_items == b.align_items && a.align_self == b.align_self && a.align_content == b.align_content &&
               a.grow == b.grow && a.shrink == b.shrink && a.basis == b.basis && a.row_gap == b.row_gap &&
               a.column_gap == b.column_gap && a.margin == b.margin && a.width == b.width && a.height == b.height &&
               a.min_width == b.min_width && a.min_height == b.min_height && a.max_width == b.max_width &&
               a.max_height == b.max_height && a.position == b.position && a.left == b.left && a.top == b.top &&
               a.right == b.right && a.bottom == b.bottom && a.aspect_ratio == b.aspect_ratio &&
               a.grid_columns == b.grid_columns && a.grid_min_column_width == b.grid_min_column_width &&
               a.safe_area == b.safe_area && a.text_wrap == b.text_wrap && a.text_ellipsis == b.text_ellipsis &&
               a.font_bold == b.font_bold && a.font_italic == b.font_italic &&
               a.font_bold_italic == b.font_bold_italic && a.icon_atlas == b.icon_atlas && a.nav_up == b.nav_up &&
               a.nav_down == b.nav_down && a.nav_left == b.nav_left && a.nav_right == b.nav_right &&
               a.translate_x == b.translate_x && a.translate_y == b.translate_y && a.scale_x == b.scale_x &&
               a.scale_y == b.scale_y && a.rotate == b.rotate && a.transitions == b.transitions &&
               a.background_gradient == b.background_gradient && a.border_gradient == b.border_gradient &&
               a.text_gradient == b.text_gradient && a.box_shadows == b.box_shadows && a.shape == b.shape &&
               a.mask == b.mask && a.mask_image == b.mask_image && a.backdrop_blur == b.backdrop_blur &&
               a.text_shadows == b.text_shadows && a.text_outline_width == b.text_outline_width &&
               same(a.text_outline_color, b.text_outline_color);
    }

    std::span<const std::string_view> transitioned_properties()
    {
        static constexpr std::array<std::string_view, 13> names = {"opacity",
                                                                   "color",
                                                                   "background-color",
                                                                   "background-tint",
                                                                   "border-color",
                                                                   "border-width",
                                                                   "border-radius",
                                                                   "padding",
                                                                   "width",
                                                                   "height",
                                                                   "translate",
                                                                   "scale",
                                                                   "rotate"};
        return names;
    }

    std::optional<assets::color> parse_style_color(std::string_view text)
    {
        return parse_color(text);
    }

    bool is_style_property(std::string_view property)
    {
        return find_property(property) != nullptr;
    }

    std::optional<stylesheet> parse_stylesheet(std::string_view text, std::string& error)
    {
        try
        {
            const std::string source = strip_comments(text);
            const std::string_view view{source};
            stylesheet out;
            std::size_t index = 0;
            int rule_number = 0;
            while (true)
            {
                while (index < view.size() && is_space(view[index]))
                {
                    ++index;
                }
                if (index >= view.size())
                {
                    break;
                }
                ++rule_number;
                const std::string where = "rule " + std::to_string(rule_number);
                const std::size_t open = view.find('{', index);
                if (open == std::string_view::npos)
                {
                    fail(where + ": '{' is missing");
                }
                const std::size_t close = view.find('}', open);
                if (close == std::string_view::npos)
                {
                    fail(where + ": '}' is missing");
                }
                const std::string_view prelude = trim(view.substr(index, open - index));
                const std::string_view block = view.substr(open + 1, close - open - 1);
                index = close + 1;
                if (prelude == ":root")
                {
                    for (declaration& entry : read_declarations(block, where))
                    {
                        if (!entry.property.starts_with("--"))
                        {
                            fail(where + ": ':root' declares variables (--name: value), not '" + entry.property + "'");
                        }
                        out.variables[entry.property] = std::move(entry.value);
                    }
                    continue;
                }
                style_rule rule;
                for (const std::string_view part : split_top_level(prelude, ','))
                {
                    rule.selectors.push_back(read_selector(trim(part), where));
                }
                rule.declarations = read_declarations(block, where);
                for (const declaration& entry : rule.declarations)
                {
                    if (entry.property.starts_with("--"))
                    {
                        fail(where + ": variables are declared in ':root', not beside a selector");
                    }
                }
                out.rules.push_back(std::move(rule));
            }
            return out;
        }
        catch (const parse_failure& problem)
        {
            error = problem.message;
            return std::nullopt;
        }
    }

    std::optional<std::vector<declaration>> parse_declarations(std::string_view text, std::string& error)
    {
        try
        {
            std::vector<declaration> out = read_declarations(strip_comments(text), "inline style");
            for (const declaration& entry : out)
            {
                if (entry.property.starts_with("--"))
                {
                    fail("inline style: variables are declared in ':root'");
                }
            }
            return out;
        }
        catch (const parse_failure& problem)
        {
            error = problem.message;
            return std::nullopt;
        }
    }

    std::string serialize_declarations(const std::vector<declaration>& declarations)
    {
        std::string out;
        for (const declaration& entry : declarations)
        {
            if (!out.empty())
            {
                out += "; ";
            }
            out += entry.property + ": " + entry.value;
        }
        return out;
    }

    std::string serialize_stylesheet(const stylesheet& sheet)
    {
        std::string out;
        if (!sheet.variables.empty())
        {
            out += ":root\n{\n";
            for (const auto& [name, value] : sheet.variables)
            {
                out.append("    ").append(name).append(": ").append(value).append(";\n");
            }
            out += "}\n";
        }
        for (const style_rule& rule : sheet.rules)
        {
            if (!out.empty())
            {
                out += "\n";
            }
            std::string selectors;
            for (const selector& sel : rule.selectors)
            {
                selectors += (selectors.empty() ? "" : ", ") + write_selector(sel);
            }
            out += selectors + "\n{\n";
            for (const declaration& entry : rule.declarations)
            {
                out.append("    ").append(entry.property).append(": ").append(entry.value).append(";\n");
            }
            out += "}\n";
        }
        return out;
    }

    bool matches(const selector& sel, std::span<const style_node> nodes, std::size_t index)
    {
        return !sel.compounds.empty() && index < nodes.size() && matches_from(sel, sel.compounds.size(), nodes, index);
    }

    std::vector<computed_style> compute_styles(std::span<const style_node> nodes,
                                               std::span<const stylesheet* const> sheets)
    {
        variable_map variables;
        for (const stylesheet* sheet : sheets)
        {
            if (sheet == nullptr)
            {
                continue;
            }
            for (const auto& [name, value] : sheet->variables)
            {
                variables[name] = value;
            }
        }

        // A declaration that applies to a node, with what orders it in the cascade.
        struct applied
        {
            std::array<int, 3> specificity;
            std::size_t sheet;
            std::size_t rule;
            const style_rule* source;
        };

        std::vector<computed_style> out(nodes.size());
        std::vector<applied> matched;
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            const style_node& node = nodes[index];
            computed_style style;
            const bool has_parent = node.parent != style_node::npos && node.parent < index;
            if (has_parent)
            {
                const computed_style& parent = out[node.parent];
                style.color = parent.color;
                style.font = parent.font;
                style.font_size = parent.font_size;
                style.font_bold = parent.font_bold;
                style.font_italic = parent.font_italic;
                style.font_bold_italic = parent.font_bold_italic;
                style.icon_atlas = parent.icon_atlas;
                style.visible = parent.visible;
                style.text_shadows = parent.text_shadows;
                style.text_outline_width = parent.text_outline_width;
                style.text_outline_color = parent.text_outline_color;
            }

            matched.clear();
            for (std::size_t sheet_index = 0; sheet_index < sheets.size(); ++sheet_index)
            {
                const stylesheet* sheet = sheets[sheet_index];
                if (sheet == nullptr)
                {
                    continue;
                }
                for (std::size_t rule_index = 0; rule_index < sheet->rules.size(); ++rule_index)
                {
                    const style_rule& rule = sheet->rules[rule_index];
                    std::optional<std::array<int, 3>> best;
                    for (const selector& sel : rule.selectors)
                    {
                        if (matches(sel, nodes, index))
                        {
                            const std::array<int, 3> specificity = sel.specificity();
                            best = !best || specificity > *best ? specificity : *best;
                        }
                    }
                    if (best)
                    {
                        matched.push_back(applied{*best, sheet_index, rule_index, &rule});
                    }
                }
            }
            std::stable_sort(
                matched.begin(),
                matched.end(),
                [](const applied& a, const applied& b)
                { return std::tie(a.specificity, a.sheet, a.rule) < std::tie(b.specificity, b.sheet, b.rule); });

            const auto apply = [&](const declaration& entry)
            {
                const property_entry* property = find_property(entry.property);
                if (property == nullptr)
                {
                    return;
                }
                const std::optional<std::string> value = resolve_variables(entry.value, variables, 0);
                if (!value)
                {
                    return;
                }
                computed_style attempt = style;
                if (property->set(attempt, *value))
                {
                    style = std::move(attempt);
                }
            };
            for (const applied& entry : matched)
            {
                for (const declaration& item : entry.source->declarations)
                {
                    apply(item);
                }
            }
            for (const declaration& item : node.inline_declarations)
            {
                apply(item);
            }
            style.effective_opacity = style.opacity * (has_parent ? out[node.parent].effective_opacity : 1.0f);
            out[index] = std::move(style);
        }
        return out;
    }
} // namespace rendering_engine::ui
