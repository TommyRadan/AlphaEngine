// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/text_edit.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace rendering_engine::ui
{
    namespace
    {
        // Whether codepoint @p index of @p text reads right to left, by the runs of its paragraph.
        bool right_to_left_at(const std::vector<assets::bidi_run>& runs, std::size_t index)
        {
            for (const assets::bidi_run& run : runs)
            {
                if (index >= run.begin && index < run.end)
                {
                    return run.direction() == assets::text_direction::right_to_left;
                }
            }
            return false;
        }

        // Where the glyphs of the cluster that holds codepoint @p index are drawn, in units of the pixel height:
        // the cluster with the greatest start at or before it, all its glyphs (a base and its marks) together.
        struct cluster_span
        {
            std::size_t start{0};
            float left{0.0f};
            float right{0.0f};
        };

        std::optional<cluster_span> span_of(const assets::shaped_line& line, std::size_t index)
        {
            std::optional<std::size_t> start;
            for (const assets::shaped_glyph& glyph : line.glyphs)
            {
                if (glyph.cluster <= index && (!start || glyph.cluster > *start))
                {
                    start = glyph.cluster;
                }
            }
            if (!start)
            {
                return std::nullopt;
            }
            cluster_span span{*start, std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
            for (const assets::shaped_glyph& glyph : line.glyphs)
            {
                if (glyph.cluster == *start)
                {
                    span.left = std::min(span.left, glyph.pen);
                    span.right = std::max(span.right, glyph.pen + glyph.advance);
                }
            }
            return span;
        }

        // Whether @p c is a control character a one-line field leaves out.
        bool is_control(char32_t c)
        {
            return c < 0x20 || c == 0x7f;
        }
    } // namespace

    std::string encode_utf8(std::u32string_view text)
    {
        std::string out;
        out.reserve(text.size());
        for (const char32_t c : text)
        {
            if (c < 0x80)
            {
                out.push_back(static_cast<char>(c));
            }
            else if (c < 0x800)
            {
                out.push_back(static_cast<char>(0xc0 | (c >> 6)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
            }
            else if (c < 0x10000)
            {
                out.push_back(static_cast<char>(0xe0 | (c >> 12)));
                out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
            }
            else
            {
                out.push_back(static_cast<char>(0xf0 | (c >> 18)));
                out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
                out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
            }
        }
        return out;
    }

    std::vector<std::size_t> cluster_boundaries(const assets::shaped_line& line, std::size_t length)
    {
        std::vector<std::size_t> out{0, length};
        for (const assets::shaped_glyph& glyph : line.glyphs)
        {
            if (glyph.cluster < length)
            {
                out.push_back(glyph.cluster);
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    float caret_offset(const assets::shaped_line& line, std::u32string_view text, std::size_t index)
    {
        if (line.glyphs.empty())
        {
            return 0.0f;
        }
        const std::vector<assets::bidi_run> runs = assets::visual_runs(text);
        if (index < text.size())
        {
            // Before a character: its cluster's leading edge, the left of a left-to-right one, the right of a
            // right-to-left one.
            const std::optional<cluster_span> span = span_of(line, index);
            if (!span)
            {
                return 0.0f;
            }
            return right_to_left_at(runs, span->start) ? span->right : span->left;
        }
        // At the end: the trailing edge of the last character, the side the next one typed goes on.
        const std::optional<cluster_span> last = span_of(line, text.empty() ? 0 : text.size() - 1);
        if (!last)
        {
            return 0.0f;
        }
        return right_to_left_at(runs, last->start) ? last->left : last->right;
    }

    std::size_t caret_index_at(const assets::shaped_line& line, std::u32string_view text, float offset)
    {
        std::size_t best = 0;
        float best_distance = std::numeric_limits<float>::max();
        for (const std::size_t index : cluster_boundaries(line, text.size()))
        {
            const float distance = std::abs(caret_offset(line, text, index) - offset);
            if (distance < best_distance)
            {
                best = index;
                best_distance = distance;
            }
        }
        return best;
    }

    void text_edit::assign(std::string_view utf8)
    {
        text = assets::decode_utf8(utf8);
        std::erase_if(text, is_control);
        if (max_length > 0 && text.size() > max_length)
        {
            text.resize(max_length);
        }
        caret = anchor = text.size();
        composition.clear();
        composition_caret = 0;
        m_boundaries.clear();
        m_undo.clear();
        m_redo.clear();
        m_typing = false;
    }

    std::string text_edit::utf8() const
    {
        return encode_utf8(text);
    }

    void text_edit::set_boundaries(std::vector<std::size_t> boundaries)
    {
        m_boundaries = std::move(boundaries);
    }

    std::pair<std::size_t, std::size_t> text_edit::selection() const
    {
        return {std::min(caret, anchor), std::max(caret, anchor)};
    }

    bool text_edit::has_selection() const
    {
        return caret != anchor;
    }

    std::string text_edit::selected() const
    {
        const auto [begin, end] = selection();
        return encode_utf8(std::u32string_view{text}.substr(begin, end - begin));
    }

    void text_edit::remember(bool typing)
    {
        if (!(typing && m_typing))
        {
            m_undo.push_back(snapshot{text, caret, anchor});
        }
        m_redo.clear();
        m_typing = typing;
    }

    void text_edit::erase_range(std::size_t begin, std::size_t end)
    {
        text.erase(begin, end - begin);
        caret = anchor = begin;
        // The shaped boundaries no longer fit the text until it is shaped again.
        m_boundaries.clear();
    }

    bool text_edit::insert(std::string_view utf8)
    {
        std::u32string typed = assets::decode_utf8(utf8);
        std::erase_if(typed, is_control);
        const auto [begin, end] = selection();
        if (typed.empty() && begin == end)
        {
            return false;
        }
        const std::size_t kept = text.size() - (end - begin);
        if (max_length > 0)
        {
            const std::size_t room = max_length > kept ? max_length - kept : 0;
            typed.resize(std::min(typed.size(), room));
        }
        if (typed.empty() && begin == end)
        {
            return false;
        }
        remember(begin == end);
        text.replace(begin, end - begin, typed);
        caret = anchor = begin + typed.size();
        m_boundaries.clear();
        return true;
    }

    std::size_t text_edit::step_from(std::size_t index, int step) const
    {
        if (m_boundaries.empty() || m_boundaries.back() != text.size())
        {
            if (step < 0)
            {
                return index > 0 ? index - 1 : 0;
            }
            return std::min(index + 1, text.size());
        }
        if (step < 0)
        {
            const auto before = std::lower_bound(m_boundaries.begin(), m_boundaries.end(), index);
            return before == m_boundaries.begin() ? 0 : *(before - 1);
        }
        const auto after = std::upper_bound(m_boundaries.begin(), m_boundaries.end(), index);
        return after == m_boundaries.end() ? text.size() : *after;
    }

    bool text_edit::erase_back()
    {
        if (has_selection())
        {
            remember(false);
            const auto [begin, end] = selection();
            erase_range(begin, end);
            return true;
        }
        if (caret == 0)
        {
            return false;
        }
        remember(false);
        erase_range(step_from(caret, -1), caret);
        return true;
    }

    bool text_edit::erase_forward()
    {
        if (has_selection())
        {
            remember(false);
            const auto [begin, end] = selection();
            erase_range(begin, end);
            return true;
        }
        if (caret >= text.size())
        {
            return false;
        }
        remember(false);
        erase_range(caret, step_from(caret, 1));
        return true;
    }

    void text_edit::move(int step, bool extend)
    {
        m_typing = false;
        if (!extend && has_selection())
        {
            // A move without extending drops the selection at its side.
            const auto [begin, end] = selection();
            caret = anchor = step < 0 ? begin : end;
            return;
        }
        caret = step_from(caret, step);
        if (!extend)
        {
            anchor = caret;
        }
    }

    void text_edit::move_to_end(bool end, bool extend)
    {
        m_typing = false;
        caret = end ? text.size() : 0;
        if (!extend)
        {
            anchor = caret;
        }
    }

    void text_edit::set_caret(std::size_t index, bool extend)
    {
        m_typing = false;
        caret = std::min(index, text.size());
        if (!extend)
        {
            anchor = caret;
        }
    }

    void text_edit::select_all()
    {
        m_typing = false;
        anchor = 0;
        caret = text.size();
    }

    std::string text_edit::cut()
    {
        const std::string taken = selected();
        if (has_selection())
        {
            remember(false);
            const auto [begin, end] = selection();
            erase_range(begin, end);
        }
        return taken;
    }

    bool text_edit::undo()
    {
        if (m_undo.empty())
        {
            return false;
        }
        m_redo.push_back(snapshot{text, caret, anchor});
        const snapshot before = m_undo.back();
        m_undo.pop_back();
        text = before.text;
        caret = before.caret;
        anchor = before.anchor;
        m_boundaries.clear();
        m_typing = false;
        return true;
    }

    bool text_edit::redo()
    {
        if (m_redo.empty())
        {
            return false;
        }
        m_undo.push_back(snapshot{text, caret, anchor});
        const snapshot after = m_redo.back();
        m_redo.pop_back();
        text = after.text;
        caret = after.caret;
        anchor = after.anchor;
        m_boundaries.clear();
        m_typing = false;
        return true;
    }

    void text_edit::set_composition(std::string_view utf8, std::size_t cursor)
    {
        composition = assets::decode_utf8(utf8);
        composition_caret = std::min(cursor, composition.size());
    }

    std::u32string text_edit::display() const
    {
        std::u32string out = text;
        out.insert(std::min(caret, out.size()), composition);
        if (password)
        {
            std::fill(out.begin(), out.end(), U'*');
        }
        return out;
    }

    std::size_t text_edit::display_caret() const
    {
        return caret + (composition.empty() ? 0 : composition_caret);
    }
} // namespace rendering_engine::ui
