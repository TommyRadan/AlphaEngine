// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/rich_text.hpp>

#include <cmath>

#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine::ui
{
    namespace
    {
        // The style an open tag sets, and the tag's name, so its closing tag finds it.
        struct open_tag
        {
            std::string name;
            rich_run style;
        };

        std::string_view trim(std::string_view text)
        {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
            {
                text.remove_prefix(1);
            }
            while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
            {
                text.remove_suffix(1);
            }
            return text;
        }

        bool same_color(const std::optional<assets::color>& a, const std::optional<assets::color>& b)
        {
            return a.has_value() == b.has_value() &&
                   (!a || (a->r == b->r && a->g == b->g && a->b == b->b && a->a == b->a));
        }

        bool same_style(const rich_run& a, const rich_run& b)
        {
            return same_color(a.color, b.color) && a.size == b.size && a.bold == b.bold && a.italic == b.italic;
        }

        std::optional<float> parse_size(std::string_view text)
        {
            text = trim(text);
            if (text.ends_with("px"))
            {
                text.remove_suffix(2);
            }
            // Digits with an optional fraction, read by hand so no locale changes the decimal point.
            float value = 0.0f;
            float fraction = 0.0f;
            bool point = false;
            bool digit = false;
            for (const char c : text)
            {
                if (c == '.' && !point)
                {
                    point = true;
                    fraction = 1.0f;
                    continue;
                }
                if (c < '0' || c > '9')
                {
                    return std::nullopt;
                }
                digit = true;
                if (point)
                {
                    fraction *= 0.1f;
                    value += static_cast<float>(c - '0') * fraction;
                }
                else
                {
                    value = value * 10.0f + static_cast<float>(c - '0');
                }
            }
            if (!digit || !(value > 0.0f) || !std::isfinite(value))
            {
                return std::nullopt;
            }
            return value;
        }
    } // namespace

    bool operator==(const rich_run& a, const rich_run& b)
    {
        return a.text == b.text && a.icon == b.icon && same_style(a, b);
    }

    std::vector<rich_run> parse_markup(std::string_view markup, const prompt_resolver& prompts)
    {
        std::vector<rich_run> runs;
        std::vector<open_tag> open;
        const auto current = [&open]() { return open.empty() ? rich_run{} : open.back().style; };
        const auto add_text = [&runs, &current](std::string_view text)
        {
            if (text.empty())
            {
                return;
            }
            rich_run style = current();
            if (!runs.empty() && runs.back().icon.empty() && same_style(runs.back(), style))
            {
                runs.back().text += text;
                return;
            }
            style.text = std::string{text};
            runs.push_back(std::move(style));
        };

        std::size_t at = 0;
        while (at < markup.size())
        {
            const std::size_t bracket = markup.find('[', at);
            if (bracket == std::string_view::npos)
            {
                add_text(markup.substr(at));
                break;
            }
            add_text(markup.substr(at, bracket - at));
            if (bracket + 1 < markup.size() && markup[bracket + 1] == '[')
            {
                add_text("[");
                at = bracket + 2;
                continue;
            }
            const std::size_t close = markup.find(']', bracket + 1);
            if (close == std::string_view::npos)
            {
                add_text(markup.substr(bracket));
                break;
            }
            const std::string_view tag = markup.substr(bracket + 1, close - bracket - 1);
            const std::size_t equals = tag.find('=');
            const std::string_view name = trim(tag.substr(0, equals));
            const std::string_view argument =
                equals == std::string_view::npos ? std::string_view{} : tag.substr(equals + 1);
            bool known = true;
            if (name.starts_with('/') && equals == std::string_view::npos)
            {
                // A closing tag ends the innermost open tag of its name, and those opened inside it.
                const std::string_view closed = name.substr(1);
                std::size_t found = open.size();
                for (std::size_t index = open.size(); index > 0; --index)
                {
                    if (open[index - 1].name == closed)
                    {
                        found = index - 1;
                        break;
                    }
                }
                known = found < open.size() || closed == "b" || closed == "i" || closed == "color" || closed == "size";
                if (found < open.size())
                {
                    open.resize(found);
                }
            }
            else if ((name == "b" || name == "i") && equals == std::string_view::npos)
            {
                rich_run style = current();
                (name == "b" ? style.bold : style.italic) = true;
                open.push_back(open_tag{std::string{name}, std::move(style)});
            }
            else if (name == "color" && equals != std::string_view::npos)
            {
                const std::optional<assets::color> color = parse_style_color(trim(argument));
                known = color.has_value();
                if (known)
                {
                    rich_run style = current();
                    style.color = color;
                    open.push_back(open_tag{"color", std::move(style)});
                }
            }
            else if (name == "size" && equals != std::string_view::npos)
            {
                const std::optional<float> size = parse_size(argument);
                known = size.has_value();
                if (known)
                {
                    rich_run style = current();
                    style.size = size;
                    open.push_back(open_tag{"size", std::move(style)});
                }
            }
            else if (name == "action" && equals != std::string_view::npos && !trim(argument).empty())
            {
                std::string icon = prompts ? prompts(trim(argument)) : std::string{};
                if (!icon.empty())
                {
                    rich_run prompt = current();
                    prompt.icon = std::move(icon);
                    runs.push_back(std::move(prompt));
                }
            }
            else if (name == "icon" && equals != std::string_view::npos && !trim(argument).empty())
            {
                rich_run icon = current();
                icon.icon = std::string{trim(argument)};
                runs.push_back(std::move(icon));
            }
            else
            {
                known = false;
            }
            if (!known)
            {
                // Not a tag: the brackets and what is between them are text.
                add_text(markup.substr(bracket, close - bracket + 1));
            }
            at = close + 1;
        }
        return runs;
    }

    std::string strip_markup(std::string_view markup)
    {
        std::string out;
        for (const rich_run& run : parse_markup(markup))
        {
            out += run.text;
        }
        return out;
    }

    std::size_t ellipsis_keep(std::span<const float> ends, float max_width, float ellipsis_width)
    {
        if (ends.empty() || ends.back() <= max_width)
        {
            return ends.size();
        }
        std::size_t kept = 0;
        while (kept < ends.size() && ends[kept] <= max_width - ellipsis_width)
        {
            ++kept;
        }
        return kept;
    }
} // namespace rendering_engine::ui
