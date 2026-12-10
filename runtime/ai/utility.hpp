// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file utility.hpp
 * @brief Utility scoring at run time: reading a consideration's input for
 *        an agent, scoring an option, and choosing among options with
 *        hysteresis and a cooldown so the choice does not flap.
 *
 * **Inputs** (assets/utility.hpp has the format): @c blackboard reads the
 * number under the key (a boolean as 0 or 1); @c distance the metres from
 * the agent's node to the position or node under the key; @c perception a
 * value of the agent's @c perception_component (with the engine's physics):
 * - @c seen, 1 while it sees a target, else 0;
 * - @c targets, how many targets it sees;
 * - @c target_distance, the metres to the nearest target it sees;
 * - @c seconds_since_seen, the seconds since it last saw a target;
 * - @c heard, 1 while it remembers a noise, else 0;
 *
 * and @c function the function registered under the key
 * (@ref register_utility_input, into @ref leaf_registry with the tasks and
 * conditions, so a game module library's go as it unloads). An input that
 * cannot be read makes its consideration answer 0.
 *
 * **Choosing.** A @ref utility_selection keeps the option chosen last and
 * when: the best option scoring above 0 takes its place only when it
 * leads the chosen one by more than the hysteresis, and not before the
 * cooldown has passed since the choice (while the chosen option still
 * scores above 0). A behaviour tree's @c utility_selector and a state tree
 * state that selects by utility choose this way (runtime/ai/behavior_tree.hpp,
 * runtime/ai/state_tree.hpp).
 *
 * Main-thread-only, as the scenes are.
 */

#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/utility.hpp>
#include <core/export.hpp>

namespace runtime
{
    struct engine_services;
    struct node;
} // namespace runtime

namespace runtime::ai
{
    struct blackboard;

    /** @brief What a consideration's input is read for: the agent, its blackboard and its scene's services. */
    struct utility_context
    {
        /** @brief The agent. */
        node& owner;
        /** @brief Its tree's blackboard. */
        const blackboard& board;
        /** @brief The services of the owner's scene, or @c nullptr in a scene no engine made. */
        const engine_services* services{nullptr};
    };

    /** @brief A @c function input: the value it reads for the agent, or none when it has none. */
    using utility_input_function = std::function<std::optional<double>(const utility_context& context)>;

    /** @brief Registers the input function @p name, replacing one of that name (see the file notes). */
    ALPHA_API void register_utility_input(std::string name, utility_input_function function);

    /** @brief Removes the input function @p name; false when there is none. */
    ALPHA_API bool unregister_utility_input(std::string_view name);

    /** @brief Whether an input function named @p name is registered. */
    ALPHA_API bool has_utility_input(std::string_view name);

    /** @brief The value of @p consideration's input for @p context's agent, or none when it cannot be read. */
    ALPHA_API std::optional<double> read_utility_input(const assets::utility_consideration& consideration,
                                                       const utility_context& context);

    /** @brief What @p consideration answers for @p context's agent, in [0, 1]; 0 when its input cannot be read. */
    ALPHA_API float score_consideration(const assets::utility_consideration& consideration,
                                        const utility_context& context);

    /**
     * @brief @p option's score for @p context's agent
     *        (assets::combine_utility_scores of its considerations' answers),
     *        each answer appended to @p answers when non-null.
     */
    ALPHA_API float score_option(const assets::utility_option& option,
                                 const utility_context& context,
                                 std::vector<float>* answers = nullptr);

    /**
     * @brief The score of each of @p options for @p context's agent, in
     *        order: what game code chooses among (@ref best_option, or a
     *        @ref utility_selection to hold a choice).
     */
    ALPHA_API std::vector<float> score_options(std::span<const assets::utility_option> options,
                                               const utility_context& context);

    /** @brief The index of the highest of @p scores above 0 (the first of equals), or none. */
    ALPHA_API std::optional<std::size_t> best_option(std::span<const float> scores) noexcept;

    /** @brief The option chosen last and since when (see the file notes). */
    struct ALPHA_API utility_selection
    {
        /** @brief The index of the option chosen; none for none. */
        static constexpr std::size_t none = static_cast<std::size_t>(-1);

        /**
         * @brief Chooses among options scoring @p scores at @p now seconds:
         *        the chosen one while no rival leads it by more than
         *        @p hysteresis or within @p cooldown seconds of its choice,
         *        else the best scoring above 0 (the first of equals);
         *        @ref none when none scores above 0.
         */
        std::size_t choose(std::span<const float> scores, float hysteresis, float cooldown, double now);

        /** @brief Takes @p index as chosen at @p since, as when the choice was made elsewhere. */
        void hold(std::size_t index, double since) noexcept;

        /** @brief Forgets the choice, so the next one is made afresh. */
        void reset() noexcept;

        /** @brief The option chosen, or @ref none. */
        std::size_t chosen() const noexcept
        {
            return m_chosen;
        }

        /** @brief When it was chosen. */
        double chosen_at() const noexcept
        {
            return m_chosen_at;
        }

    private:
        std::size_t m_chosen{none};
        double m_chosen_at{0.0};
    };
} // namespace runtime::ai
