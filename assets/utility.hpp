// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file utility.hpp
 * @brief Utility scoring as plain data: an option's considerations, each
 *        an input normalised over a range and mapped through a response
 *        curve, and how their outputs combine into the option's score.
 *
 * An option (a child of a behaviour tree's @c utility_selector, a child
 * state of a state tree state that selects by utility) carries a
 * @c "utility" object:
 * @code
 * "utility": {
 *     "weight": 1.5,
 *     "considerations": [
 *         { "name": "hunger", "input": "blackboard", "key": "hunger", "range": [0, 100], "curve": "in_quad" },
 *         { "input": "distance", "key": "food", "range": [0, 40], "invert": true },
 *         { "input": "perception", "key": "seen" },
 *         { "input": "function", "key": "threat", "curve": [[0, 0], [0.5, 0.2], [1, 1]] }
 *     ]
 * }
 * @endcode
 *
 * **A consideration** reads its @c input (runtime/ai/utility.hpp reads
 * them): @c blackboard, the number under @c key; @c distance, the metres
 * from the agent to the node or position under @c key; @c perception, the
 * value of the agent's perception @c key names (@c seen, @c targets,
 * @c target_distance, @c seconds_since_seen, @c heard); @c function, the function registered (in C++ or
 * Lua) under @c key. It normalises the value over its @c range, @c [min,
 * max] (@c [0, 1] by default; a range from high to low is read the other
 * way round), to [0, 1], clamped; @c invert takes 1 less that; and its
 * @c curve maps the result: an easing's name (@c linear by default,
 * core/math/easing.hpp) or a keyed curve, an array of @c [x, y] points with
 * rising @c x, blended linearly between them and held flat beyond them.
 * What it answers is clamped to [0, 1]. A consideration whose input cannot
 * be read (no such key, no perception, no function) answers 0.
 *
 * **An option's score** is the product of its considerations' answers,
 * each first raised towards 1 by how many there are, so an option of many
 * considerations is not beaten for having many
 * (@ref combine_utility_scores), times its @c weight (1 by default, 0 or
 * more). An option without considerations scores its weight.
 *
 * A key the format does not list is a warning; a value of the wrong kind
 * is an error.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/curve.hpp>
#include <core/math/easing.hpp>

namespace assets
{
    /** @brief What a consideration reads (see the file notes). */
    enum class utility_input : std::uint8_t
    {
        blackboard,
        distance,
        perception,
        function,
    };

    /** @brief The name of @p input in a file. */
    ALPHA_API std::string_view utility_input_name(utility_input input) noexcept;

    /** @brief The input named @p name, or none. */
    ALPHA_API std::optional<utility_input> utility_input_from_name(std::string_view name) noexcept;

    /** @brief The most considerations an option holds. */
    inline constexpr std::size_t max_utility_considerations = 32;

    /** @brief The most points a keyed response curve holds. */
    inline constexpr std::size_t max_utility_curve_points = 64;

    /** @brief A consideration's response curve: an easing, or a keyed curve when it has keys. */
    struct utility_curve
    {
        core::math::easing ease{core::math::easing::linear};
        /** @brief The keyed curve's points, @c x rising; empty for the easing. */
        core::math::curve<float> keyed;
    };

    /** @brief One consideration of an option (see the file notes). */
    struct utility_consideration
    {
        /** @brief Its label, what a tool shows; empty for none. */
        std::string name;
        utility_input input{utility_input::blackboard};
        /** @brief The blackboard key, the perception value or the function it reads. */
        std::string key;
        /** @brief The value that normalises to 0. */
        float range_min{0.0f};
        /** @brief The value that normalises to 1. */
        float range_max{1.0f};
        /** @brief Whether the normalised value is taken from 1. */
        bool invert{false};
        utility_curve curve;
    };

    /** @brief What an option is scored by: its considerations and its weight. */
    struct utility_option
    {
        /** @brief Whether the option carries a @c utility object at all. */
        bool present{false};
        float weight{1.0f};
        std::vector<utility_consideration> considerations;
    };

    /** @brief @p curve at @p x, in [0, 1] (both clamped). */
    ALPHA_API float evaluate_utility_curve(const utility_curve& curve, float x) noexcept;

    /** @brief @p value normalised over @p consideration's range, inverted when it says so, in [0, 1]. */
    ALPHA_API float normalize_utility_input(const utility_consideration& consideration, double value) noexcept;

    /** @brief What @p consideration answers for the input @p value: normalised, then through its curve. */
    ALPHA_API float respond(const utility_consideration& consideration, double value) noexcept;

    /**
     * @brief The score of an option whose considerations answered
     *        @p answers, times @p weight: each answer @c a raised by
     *        @c (1 - a) * (1 - 1 / n) * a, n the number of answers, before
     *        they multiply. @p weight alone for no answers.
     */
    ALPHA_API float combine_utility_scores(std::span<const float> answers, float weight) noexcept;
} // namespace assets
