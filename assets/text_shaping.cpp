// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/text_shaping.hpp>

#include <algorithm>
#include <cstddef>
#include <utility>

#include <hb.h>

#include <assets/sdf_font.hpp>

namespace assets
{
    namespace
    {
        constexpr char32_t replacement_character = 0xFFFD;

        // The bidirectional types the levels are resolved from: a subset of
        // Unicode's Bidi_Class (the number separators and terminators by
        // their common characters), with every other neutral but whitespace
        // as ON.
        enum class bidi_type : std::uint8_t
        {
            l,
            r,
            al,
            en,
            an,
            es,
            cs,
            et,
            nsm,
            ws,
            on,
        };

        hb_unicode_funcs_t* unicode()
        {
            return hb_unicode_funcs_get_default();
        }

        bool is_letter(hb_unicode_general_category_t category)
        {
            switch (category)
            {
            case HB_UNICODE_GENERAL_CATEGORY_LOWERCASE_LETTER:
            case HB_UNICODE_GENERAL_CATEGORY_MODIFIER_LETTER:
            case HB_UNICODE_GENERAL_CATEGORY_OTHER_LETTER:
            case HB_UNICODE_GENERAL_CATEGORY_TITLECASE_LETTER:
            case HB_UNICODE_GENERAL_CATEGORY_UPPERCASE_LETTER:
            case HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK:
                return true;
            default:
                return false;
            }
        }

        bool is_number(hb_unicode_general_category_t category)
        {
            return category == HB_UNICODE_GENERAL_CATEGORY_DECIMAL_NUMBER ||
                   category == HB_UNICODE_GENERAL_CATEGORY_LETTER_NUMBER ||
                   category == HB_UNICODE_GENERAL_CATEGORY_OTHER_NUMBER;
        }

        // Whether the codepoint belongs with the character before it: a
        // combining mark, a joiner or a variation selector.
        bool attaches(hb_unicode_general_category_t category)
        {
            return category == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
                   category == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK ||
                   category == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK ||
                   category == HB_UNICODE_GENERAL_CATEGORY_FORMAT;
        }

        // The strong right-to-left type of a right-to-left script's block
        // (Arabic's is AL), which its letters, punctuation and symbols take,
        // or std::nullopt.
        std::optional<bidi_type> right_to_left_block(char32_t c)
        {
            if ((c >= 0x0590 && c <= 0x05FF) || (c >= 0x07C0 && c <= 0x085F) || (c >= 0xFB1D && c <= 0xFB4F) ||
                (c >= 0x10800 && c <= 0x10FFF) || (c >= 0x1E800 && c <= 0x1EFFF))
            {
                return bidi_type::r;
            }
            if ((c >= 0x0600 && c <= 0x07BF) || (c >= 0x0860 && c <= 0x08FF) || (c >= 0xFB50 && c <= 0xFDFF) ||
                (c >= 0xFE70 && c <= 0xFEFE))
            {
                return bidi_type::al;
            }
            return std::nullopt;
        }

        bidi_type classify(char32_t c)
        {
            if (c == 0x200E)
            {
                return bidi_type::l;
            }
            if (c == 0x200F)
            {
                return bidi_type::r;
            }
            if (c == 0x061C)
            {
                return bidi_type::al;
            }
            if ((c >= 0x0660 && c <= 0x0669) || c == 0x066B || c == 0x066C)
            {
                return bidi_type::an;
            }
            if ((c >= U'0' && c <= U'9') || (c >= 0x06F0 && c <= 0x06F9) || (c >= 0xFF10 && c <= 0xFF19))
            {
                return bidi_type::en;
            }
            switch (c)
            {
            case U'+':
            case U'-':
            case 0x2212:
            case 0xFB29:
            case 0xFE62:
            case 0xFE63:
            case 0xFF0B:
            case 0xFF0D:
                return bidi_type::es;
            case U',':
            case U'.':
            case U'/':
            case U':':
            case 0x00A0:
            case 0x060C:
            case 0x202F:
            case 0x2044:
            case 0xFE50:
            case 0xFE52:
            case 0xFE55:
            case 0xFF0C:
            case 0xFF0E:
            case 0xFF0F:
            case 0xFF1A:
                return bidi_type::cs;
            case U'#':
            case U'$':
            case U'%':
            case 0x00B0:
            case 0x00B1:
            case 0x0609:
            case 0x060A:
            case 0x066A:
            case 0xFE5F:
            case 0xFE69:
            case 0xFE6A:
            case 0xFF03:
            case 0xFF04:
            case 0xFF05:
            case 0xFFE0:
            case 0xFFE1:
            case 0xFFE5:
            case 0xFFE6:
                return bidi_type::et;
            default:
                break;
            }
            if ((c >= 0x00A2 && c <= 0x00A5) || (c >= 0x2030 && c <= 0x2034) || (c >= 0x20A0 && c <= 0x20CF))
            {
                return bidi_type::et;
            }
            const hb_unicode_general_category_t category = hb_unicode_general_category(unicode(), c);
            switch (category)
            {
            case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
            case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK:
            case HB_UNICODE_GENERAL_CATEGORY_FORMAT:
                return bidi_type::nsm;
            case HB_UNICODE_GENERAL_CATEGORY_SPACE_SEPARATOR:
            case HB_UNICODE_GENERAL_CATEGORY_LINE_SEPARATOR:
            case HB_UNICODE_GENERAL_CATEGORY_PARAGRAPH_SEPARATOR:
                return bidi_type::ws;
            default:
                break;
            }
            if (c == U'\t')
            {
                return bidi_type::ws;
            }
            // A right-to-left block's letters, punctuation and symbols (the
            // Arabic question mark, the Hebrew maqaf) are strong; its numbers,
            // separators and terminators were classed above.
            if (const std::optional<bidi_type> block = right_to_left_block(c))
            {
                return *block;
            }
            if (is_letter(category) || is_number(category))
            {
                return bidi_type::l;
            }
            return bidi_type::on;
        }

        bool is_strong(bidi_type type)
        {
            return type == bidi_type::l || type == bidi_type::r || type == bidi_type::al;
        }

        // A neutral's view of a type: numbers count as right to left.
        bidi_type neutral_side(bidi_type type)
        {
            return type == bidi_type::en || type == bidi_type::an || type == bidi_type::al ? bidi_type::r : type;
        }

        // The script a codepoint's run is shaped in: a codepoint of no script
        // of its own (a space, a digit, a mark) takes its neighbour's.
        std::vector<hb_script_t> scripts_of(std::u32string_view text)
        {
            std::vector<hb_script_t> scripts(text.size(), HB_SCRIPT_COMMON);
            hb_script_t last = HB_SCRIPT_INVALID;
            for (std::size_t index = 0; index < text.size(); ++index)
            {
                const hb_script_t script = hb_unicode_script(unicode(), text[index]);
                if (script != HB_SCRIPT_COMMON && script != HB_SCRIPT_INHERITED && script != HB_SCRIPT_UNKNOWN)
                {
                    last = script;
                }
                scripts[index] = last;
            }
            // Leading codepoints of no script take the first script after them.
            hb_script_t next = HB_SCRIPT_COMMON;
            for (std::size_t index = text.size(); index-- > 0;)
            {
                if (scripts[index] == HB_SCRIPT_INVALID)
                {
                    scripts[index] = next;
                }
                else
                {
                    next = scripts[index];
                }
            }
            return scripts;
        }
    } // namespace

    std::u32string decode_utf8(std::string_view text)
    {
        std::u32string out;
        out.reserve(text.size());
        std::size_t index = 0;
        while (index < text.size())
        {
            const auto lead = static_cast<unsigned char>(text[index]);
            if (lead < 0x80)
            {
                out.push_back(lead);
                ++index;
                continue;
            }
            std::size_t length = 0;
            char32_t codepoint = 0;
            char32_t smallest = 0;
            if ((lead & 0xE0) == 0xC0)
            {
                length = 2;
                codepoint = lead & 0x1Fu;
                smallest = 0x80;
            }
            else if ((lead & 0xF0) == 0xE0)
            {
                length = 3;
                codepoint = lead & 0x0Fu;
                smallest = 0x800;
            }
            else if ((lead & 0xF8) == 0xF0)
            {
                length = 4;
                codepoint = lead & 0x07u;
                smallest = 0x10000;
            }
            bool valid = length != 0 && text.size() - index >= length;
            for (std::size_t k = 1; valid && k < length; ++k)
            {
                const auto continuation = static_cast<unsigned char>(text[index + k]);
                valid = (continuation & 0xC0) == 0x80;
                codepoint = (codepoint << 6) | (continuation & 0x3Fu);
            }
            if (valid && (codepoint < smallest || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)))
            {
                valid = false;
            }
            if (!valid)
            {
                out.push_back(replacement_character);
                ++index;
                continue;
            }
            out.push_back(codepoint);
            index += length;
        }
        return out;
    }

    std::vector<std::uint8_t>
    bidi_levels(std::u32string_view text, paragraph_direction direction, text_direction* resolved)
    {
        std::vector<bidi_type> types(text.size());
        std::transform(text.begin(), text.end(), types.begin(), classify);

        // The paragraph level: forced, or the first strong character's.
        std::uint8_t paragraph = 0;
        if (direction == paragraph_direction::right_to_left)
        {
            paragraph = 1;
        }
        else if (direction == paragraph_direction::automatic)
        {
            const auto strong = std::find_if(types.begin(), types.end(), is_strong);
            paragraph = strong != types.end() && *strong != bidi_type::l ? 1 : 0;
        }
        if (resolved != nullptr)
        {
            *resolved = paragraph != 0 ? text_direction::right_to_left : text_direction::left_to_right;
        }
        const bidi_type edge = paragraph != 0 ? bidi_type::r : bidi_type::l;

        // W1: a mark takes the type of what it sits on.
        bidi_type previous = edge;
        for (bidi_type& type : types)
        {
            if (type == bidi_type::nsm)
            {
                type = previous;
            }
            previous = type;
        }
        // W2: a European number after Arabic letters is an Arabic number.
        bidi_type strong = edge;
        for (bidi_type& type : types)
        {
            if (is_strong(type))
            {
                strong = type;
            }
            if (type == bidi_type::en && strong == bidi_type::al)
            {
                type = bidi_type::an;
            }
        }
        // W3: Arabic letters are right-to-left letters.
        std::replace(types.begin(), types.end(), bidi_type::al, bidi_type::r);
        // W4: one separator between two numbers of a kind belongs to them
        // (2.0, 1,000, 3-4).
        for (std::size_t index = 1; index + 1 < types.size(); ++index)
        {
            const bidi_type before = types[index - 1];
            const bidi_type after = types[index + 1];
            if (before != after || (before != bidi_type::en && before != bidi_type::an))
            {
                continue;
            }
            if ((types[index] == bidi_type::es && before == bidi_type::en) || types[index] == bidi_type::cs)
            {
                types[index] = before;
            }
        }
        // W5: a terminator (a currency sign, a percent sign) beside a
        // European number belongs to it.
        for (std::size_t start = 0; start < types.size();)
        {
            if (types[start] != bidi_type::et)
            {
                ++start;
                continue;
            }
            std::size_t end = start;
            while (end < types.size() && types[end] == bidi_type::et)
            {
                ++end;
            }
            if ((start > 0 && types[start - 1] == bidi_type::en) || (end < types.size() && types[end] == bidi_type::en))
            {
                std::fill(types.begin() + static_cast<std::ptrdiff_t>(start),
                          types.begin() + static_cast<std::ptrdiff_t>(end),
                          bidi_type::en);
            }
            start = end;
        }
        // W6: every other separator or terminator is a neutral.
        for (bidi_type& type : types)
        {
            if (type == bidi_type::es || type == bidi_type::cs || type == bidi_type::et)
            {
                type = bidi_type::on;
            }
        }
        // W7: a European number after a left-to-right letter reads left to
        // right.
        strong = edge;
        for (bidi_type& type : types)
        {
            if (type == bidi_type::l || type == bidi_type::r)
            {
                strong = type;
            }
            else if (type == bidi_type::en && strong == bidi_type::l)
            {
                type = bidi_type::l;
            }
        }
        // N1 and N2: a run of neutrals between two of one direction takes
        // it, and the paragraph's direction otherwise.
        for (std::size_t start = 0; start < types.size();)
        {
            if (types[start] != bidi_type::ws && types[start] != bidi_type::on)
            {
                ++start;
                continue;
            }
            std::size_t end = start;
            while (end < types.size() && (types[end] == bidi_type::ws || types[end] == bidi_type::on))
            {
                ++end;
            }
            const bidi_type before = start == 0 ? edge : neutral_side(types[start - 1]);
            const bidi_type after = end == types.size() ? edge : neutral_side(types[end]);
            const bidi_type taken = before == after ? before : edge;
            for (std::size_t index = start; index < end; ++index)
            {
                // Kept apart from the strong types: L1 below still needs the whitespace.
                types[index] = types[index] == bidi_type::ws && taken == edge ? bidi_type::ws : taken;
            }
            start = end;
        }

        // I1 and I2: the implicit levels.
        std::vector<std::uint8_t> levels(text.size(), paragraph);
        for (std::size_t index = 0; index < types.size(); ++index)
        {
            const bidi_type type = types[index];
            if (paragraph == 0)
            {
                levels[index] = type == bidi_type::r ? 1 : (type == bidi_type::en || type == bidi_type::an ? 2 : 0);
            }
            else
            {
                levels[index] = type == bidi_type::l || type == bidi_type::en || type == bidi_type::an ? 2 : 1;
            }
        }
        // L1: whitespace at the end of the line takes the paragraph's level.
        for (std::size_t index = text.size(); index-- > 0;)
        {
            if (classify(text[index]) != bidi_type::ws)
            {
                break;
            }
            levels[index] = paragraph;
        }
        return levels;
    }

    std::vector<bidi_run> visual_runs(std::u32string_view text, paragraph_direction direction, text_direction* resolved)
    {
        const std::vector<std::uint8_t> levels = bidi_levels(text, direction, resolved);
        std::vector<bidi_run> runs;
        for (std::size_t index = 0; index < levels.size(); ++index)
        {
            if (runs.empty() || runs.back().level != levels[index])
            {
                runs.push_back(bidi_run{index, index + 1, levels[index]});
            }
            else
            {
                runs.back().end = index + 1;
            }
        }
        // L2: from the highest level down to the lowest odd one, every
        // stretch of runs at that level or above reverses.
        std::uint8_t highest = 0;
        std::uint8_t lowest_odd = 255;
        for (const bidi_run& run : runs)
        {
            highest = std::max(highest, run.level);
            if ((run.level & 1u) != 0)
            {
                lowest_odd = std::min(lowest_odd, run.level);
            }
        }
        for (int level = highest; level >= lowest_odd && level > 0; --level)
        {
            for (auto first = runs.begin(); first != runs.end();)
            {
                if (first->level < level)
                {
                    ++first;
                    continue;
                }
                auto last = first;
                while (last != runs.end() && last->level >= level)
                {
                    ++last;
                }
                std::reverse(first, last);
                first = last;
            }
        }
        return runs;
    }

    shaped_text shape_text(std::string_view text, std::span<const sdf_font* const> faces, paragraph_direction direction)
    {
        shaped_text out;
        if (text.empty() || faces.empty() || faces.front() == nullptr)
        {
            return out;
        }
        const std::u32string decoded = decode_utf8(text);
        std::size_t line_start = 0;
        while (line_start <= decoded.size())
        {
            std::size_t line_end = decoded.find(U'\n', line_start);
            if (line_end == std::u32string::npos)
            {
                line_end = decoded.size();
            }
            std::u32string line = decoded.substr(line_start, line_end - line_start);
            std::erase(line, U'\r');

            shaped_line shaped{};
            const std::vector<bidi_run> runs = visual_runs(line, direction, &shaped.direction);
            const std::vector<hb_script_t> scripts = scripts_of(line);

            // The face of each codepoint (see the file comment).
            std::vector<std::uint32_t> face_of(line.size(), 0);
            for (std::size_t index = 0; index < line.size(); ++index)
            {
                const char32_t c = line[index];
                const hb_unicode_general_category_t category = hb_unicode_general_category(unicode(), c);
                const bool follows = index > 0 && scripts[index] == scripts[index - 1];
                if (follows && attaches(category))
                {
                    face_of[index] = face_of[index - 1];
                    continue;
                }
                if (follows && !is_letter(category) && !is_number(category) &&
                    faces[face_of[index - 1]]->glyph_index(c) != 0)
                {
                    face_of[index] = face_of[index - 1];
                    continue;
                }
                for (std::size_t face = 0; face < faces.size(); ++face)
                {
                    if (faces[face] != nullptr && faces[face]->glyph_index(c) != 0)
                    {
                        face_of[index] = static_cast<std::uint32_t>(face);
                        break;
                    }
                }
            }

            float pen = 0.0f;
            for (const bidi_run& run : runs)
            {
                // The pieces of one face and script, in logical order; a
                // right-to-left run draws them last first.
                std::vector<std::pair<std::size_t, std::size_t>> pieces;
                for (std::size_t index = run.begin; index < run.end; ++index)
                {
                    if (pieces.empty() || face_of[index] != face_of[pieces.back().first] ||
                        scripts[index] != scripts[pieces.back().first])
                    {
                        pieces.emplace_back(index, index + 1);
                    }
                    else
                    {
                        pieces.back().second = index + 1;
                    }
                }
                const bool right_to_left = run.direction() == text_direction::right_to_left;
                if (right_to_left)
                {
                    std::reverse(pieces.begin(), pieces.end());
                }
                for (const auto& [begin, end] : pieces)
                {
                    const std::uint32_t face = face_of[begin];
                    const sdf_font& font = *faces[face];
                    // The face's pixels at its base size, drawn at the primary face's em.
                    const sdf_font& primary = *faces.front();
                    const float to_units = (primary.em_size() / primary.base_size()) / font.em_size();
                    for (const sdf_shaped_glyph& glyph :
                         font.shape(line, begin, end, right_to_left, static_cast<std::uint32_t>(scripts[begin])))
                    {
                        if (glyph.glyph == 0)
                        {
                            if (!out.first_missing && glyph.cluster < line.size())
                            {
                                out.first_missing = line[glyph.cluster];
                            }
                            continue;
                        }
                        shaped_glyph placed{};
                        placed.face = face;
                        placed.glyph = glyph.glyph;
                        placed.cluster = glyph.cluster;
                        placed.pen = pen;
                        placed.offset = glyph.offset * to_units;
                        placed.advance = glyph.advance * to_units;
                        placed.scale = to_units;
                        pen += placed.advance;
                        shaped.glyphs.push_back(placed);
                    }
                }
            }
            shaped.width = pen;
            out.lines.push_back(std::move(shaped));
            line_start = line_end + 1;
        }
        return out;
    }
} // namespace assets
