// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file rich_text.hpp
 * @brief Rich text: the markup a rich label's text is written in, and
 *        where a line too long for its box is cut for an ellipsis.
 *
 * A rich label (@ref label::set_rich, a document label's @c rich) reads
 * its text as markup of bracketed tags:
 * - @c [b] ... @c [/b], bold, and @c [i] ... @c [/i], italic: the style's
 *   @c font-bold, @c font-italic or @c font-bold-italic face where it names
 *   one, else the label's own font drawn thicker or slanted;
 * - @c [color=#ffcc00] ... @c [/color], a colour as a stylesheet writes it;
 * - @c [size=24] ... @c [/size], a size in points;
 * - @c [icon=coin], the icon of that name from the style's @c icon-atlas
 *   (assets/icon_atlas.hpp), drawn inline as tall as the text around it;
 * - @c [action=jump], a prompt: the icon of the control the player uses
 *   for that input action, which the label's prompt resolver names
 *   (@ref label::set_prompt_resolver; the runtime's follows the device the
 *   player used last and the action's bindings);
 * - @c [[ for a literal @c [.
 *
 * Tags nest; a closing tag ends the innermost open tag of its name and any
 * opened inside it. Text in brackets that is no tag above stays as it is,
 * so a plain label's text reads the same as rich text unless it holds a
 * tag.
 */

#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/color.hpp>
#include <core/export.hpp>

namespace rendering_engine::ui
{
    /** @brief A piece of rich text in one style: text, or an icon. */
    struct rich_run
    {
        /** @brief The run's UTF-8 text, which may hold line breaks; empty for an icon. */
        std::string text;
        /** @brief The icon's name in the atlas; empty for text. */
        std::string icon;
        /** @brief The colour set by @c [color]; unset takes the label's. */
        std::optional<assets::color> color;
        /** @brief The size set by @c [size], in points; unset takes the label's. */
        std::optional<float> size;
        bool bold{false};
        bool italic{false};
    };

    /** @brief Whether @p a and @p b are the same run in the same style. */
    ALPHA_API bool operator==(const rich_run& a, const rich_run& b);

    /** @brief The icon a prompt for an input action shows, by the action's name; empty for none. */
    using prompt_resolver = std::function<std::string(std::string_view action)>;

    /**
     * @brief @p markup as runs in order (see the file comment), adjacent text
     *        of one style joined, each @c [action=...] the icon @p prompts
     *        names (left out without one, or when it names none).
     */
    ALPHA_API std::vector<rich_run> parse_markup(std::string_view markup, const prompt_resolver& prompts = {});

    /** @brief The text @p markup shows, without its tags (an icon shows nothing). */
    ALPHA_API std::string strip_markup(std::string_view markup);

    /**
     * @brief How many of a line's pieces, whose far edges lie at @p ends
     *        (from the line's start, in order), it keeps within
     *        @p max_width: all of them when the line fits, else those that
     *        end within @p max_width less @p ellipsis_width, the room the
     *        ellipsis after them takes.
     */
    ALPHA_API std::size_t ellipsis_keep(std::span<const float> ends, float max_width, float ellipsis_width);
} // namespace rendering_engine::ui
