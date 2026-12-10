// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_animation.hpp
 * @brief Keyframed UI animations: named timelines of tracks on widgets'
 *        style properties, read from a document's @c animations or a
 *        @c .uianim.json asset, and the playhead that plays one.
 *
 * Device-free. An animation (@ref ui_animation) is a duration, tracks and
 * events: a track keys one property of one widget, by the widget's name,
 * any property a transition animates (@ref transitioned_properties), each
 * key a time, a value and the curve the value eases along from the key
 * before it; an event is a name at a time. A @ref ui_animation_playhead
 * plays one forwards or backwards at a speed, once or looping, reports the
 * events its time passed in each step, once per pass, and samples every
 * track at its time (@ref sample_track), which the runtime writes over the
 * widgets' styles (runtime/components/ui_document_component.hpp).
 *
 * @code{.json}
 * { "format": "alphaengine.uianim", "version": 1, "animations": [
 *   { "name": "open", "duration": 0.4,
 *     "tracks": [
 *       { "widget": "menu", "property": "opacity",
 *         "keys": [ { "time": 0, "value": 0 }, { "time": 0.4, "value": 1, "easing": "out_cubic" } ] },
 *       { "widget": "menu", "property": "translate",
 *         "keys": [ { "time": 0, "value": [0, 40] }, { "time": 0.4, "value": [0, 0], "easing": "out_back" } ] } ],
 *     "events": [ { "time": 0.4, "name": "shown" } ] } ] }
 * @endcode
 *
 * A value is a number, an array of up to four numbers (a translation's x and
 * y, a box's top, right, bottom and left) or, for a colour property, a
 * colour as a stylesheet writes one (@c "#ff8800"); a single number scales
 * both axes.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/easing.hpp>
#include <rendering_engine/ui/transitions.hpp>

namespace rendering_engine::ui
{
    /** @brief One key of a track: the value at a time and the curve it is eased in along from the key before. */
    struct ui_animation_key
    {
        float time{0.0f};
        style_values value{};
        core::math::easing curve{core::math::easing::linear};

        bool operator==(const ui_animation_key&) const = default;
    };

    /** @brief One widget's property, keyed over time, the keys in time order. */
    struct ui_animation_track
    {
        std::string widget;
        std::string property;
        std::vector<ui_animation_key> keys;

        bool operator==(const ui_animation_track&) const = default;
    };

    /** @brief A name at a time of an animation. */
    struct ui_animation_event
    {
        float time{0.0f};
        std::string name;

        bool operator==(const ui_animation_event&) const = default;
    };

    /** @brief One named timeline (see the file comment). */
    struct ui_animation
    {
        std::string name;
        /** @brief Seconds; the last key's time when the file names none. */
        float duration{0.0f};
        /** @brief Whether it plays again from its start when it reaches its end, unless the play asks otherwise. */
        bool loop{false};
        std::vector<ui_animation_track> tracks;
        std::vector<ui_animation_event> events;

        bool operator==(const ui_animation&) const = default;
    };

    /**
     * @brief Reads the animations of @p json, a JSON array of them, as a
     *        document's @c animations holds them; nothing, with @p error
     *        naming the place, for one that is malformed.
     * @param where What @p error calls the array (@c "animations").
     */
    ALPHA_API std::optional<std::vector<ui_animation>>
    parse_ui_animation_list(std::string_view json, std::string_view where, std::string& error);

    /** @brief Reads a @c .uianim.json file's text; nothing, with @p error, for one that is malformed. */
    ALPHA_API std::optional<std::vector<ui_animation>> parse_ui_animations(std::string_view text, std::string& error);

    /** @brief Writes @p animations as a JSON array that @ref parse_ui_animation_list reads back the same. */
    ALPHA_API std::string serialize_ui_animation_list(const std::vector<ui_animation>& animations);

    /** @brief Writes @p animations as a @c .uianim.json file's text. */
    ALPHA_API std::string serialize_ui_animations(const std::vector<ui_animation>& animations);

    /**
     * @brief @p track's value at @p time: the first key's before it, the
     *        last key's after it, and between two keys the earlier's eased
     *        towards the later's along the later's curve; nothing for a track
     *        without keys.
     */
    ALPHA_API std::optional<style_values> sample_track(const ui_animation_track& track, float time);

    /** @brief How a play runs. */
    struct ui_play_options
    {
        /** @brief Times faster than authored; a negative speed plays backwards, as @ref reverse does. */
        float speed{1.0f};
        /** @brief Whether it plays from its end towards its start. */
        bool reverse{false};
        /** @brief Whether it plays again when it reaches its end; unset takes the animation's own. */
        std::optional<bool> loop;
    };

    /**
     * @brief Where a play of an animation stands: its time, its direction
     *        and whether it is still running.
     */
    class ALPHA_API ui_animation_playhead
    {
    public:
        ui_animation_playhead() = default;

        /** @brief Starts @p animation (held by the caller while this plays it) from its start, or its end in reverse.
         */
        ui_animation_playhead(const ui_animation& animation, const ui_play_options& options);

        /**
         * @brief Moves the time on by @p seconds, and adds to @p events the
         *        names of the events it passed, in the order it passed them,
         *        each once per pass (one on the time it starts from fires
         *        as it leaves it, at its very start).
         * @return Whether it reached its end and stopped in this step.
         */
        bool advance(float seconds, std::vector<std::string>& events);

        /**
         * @brief Sends it to its end at once, as reduced motion asks, adding
         *        the events it had still to pass to @p events; a loop, which
         *        has no end, stops where it is.
         * @return Whether it reached its end (false for a loop, or a play
         *         that had stopped already).
         */
        bool finish(std::vector<std::string>& events);

        float time() const noexcept
        {
            return m_time;
        }

        /** @brief Whether it is still moving. */
        bool playing() const noexcept
        {
            return m_playing;
        }

        const ui_animation* animation() const noexcept
        {
            return m_animation;
        }

    private:
        // Adds the events in (from, to] going forwards, or [to, from) going backwards, to @p events.
        void collect(float from, float to, std::vector<std::string>& events) const;

        const ui_animation* m_animation{nullptr};
        float m_time{0.0f};
        float m_speed{1.0f};
        bool m_loop{false};
        bool m_playing{false};
        bool m_started{false};
    };
} // namespace rendering_engine::ui
