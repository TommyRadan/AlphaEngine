// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ai"

#include <runtime/ai/utility.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

#include <alpha/config.hpp>
#include <core/math/dvec3.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/node.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/perception_component.hpp>
#endif

namespace runtime::ai
{
    namespace
    {
        std::optional<double> perception_value([[maybe_unused]] node& owner, [[maybe_unused]] std::string_view name)
        {
#if ALPHA_WITH_PHYSICS
            const perception_component* perception = owner.get_component<perception_component>();
            if (perception == nullptr)
            {
                return std::nullopt;
            }
            const std::vector<perceived_target>& targets = perception->targets();
            if (name == "seen")
            {
                return perception->target() != nullptr ? 1.0 : 0.0;
            }
            if (name == "targets")
            {
                return static_cast<double>(std::count_if(
                    targets.begin(), targets.end(), [](const perceived_target& target) { return target.visible; }));
            }
            if (name == "target_distance")
            {
                std::optional<double> nearest;
                for (const perceived_target& target : targets)
                {
                    if (target.visible && (!nearest.has_value() || target.last_distance < *nearest))
                    {
                        nearest = static_cast<double>(target.last_distance);
                    }
                }
                return nearest;
            }
            if (name == "seconds_since_seen")
            {
                if (targets.empty())
                {
                    return std::nullopt;
                }
                return perception->clock() - targets.front().last_seen;
            }
            if (name == "heard")
            {
                return perception->heard().has_value() ? 1.0 : 0.0;
            }
#endif
            return std::nullopt;
        }
    } // namespace

    void register_utility_input(std::string name, utility_input_function function)
    {
        leaf_registry::instance().add_input(std::move(name), std::move(function));
    }

    bool unregister_utility_input(std::string_view name)
    {
        return leaf_registry::instance().remove_input(name);
    }

    bool has_utility_input(std::string_view name)
    {
        return leaf_registry::instance().has_input(name);
    }

    std::optional<double> read_utility_input(const assets::utility_consideration& consideration,
                                             const utility_context& context)
    {
        switch (consideration.input)
        {
        case assets::utility_input::blackboard:
        {
            const blackboard_value* value = context.board.find(consideration.key);
            if (value == nullptr)
            {
                return std::nullopt;
            }
            if (const double* number = std::get_if<double>(value))
            {
                return *number;
            }
            if (const bool* flag = std::get_if<bool>(value))
            {
                return *flag ? 1.0 : 0.0;
            }
            return std::nullopt;
        }
        case assets::utility_input::distance:
        {
            const std::optional<core::math::dvec3> position = context.board.get_position(consideration.key);
            if (!position.has_value())
            {
                return std::nullopt;
            }
            return core::math::distance(context.owner.world_position(), *position);
        }
        case assets::utility_input::perception:
            return perception_value(context.owner, consideration.key);
        case assets::utility_input::function:
        {
            const utility_input_function* function = leaf_registry::instance().find_input(consideration.key);
            if (function == nullptr || !*function)
            {
                return std::nullopt;
            }
            return (*function)(context);
        }
        }
        return std::nullopt;
    }

    float score_consideration(const assets::utility_consideration& consideration, const utility_context& context)
    {
        const std::optional<double> value = read_utility_input(consideration, context);
        return value.has_value() ? assets::respond(consideration, *value) : 0.0f;
    }

    float
    score_option(const assets::utility_option& option, const utility_context& context, std::vector<float>* answers)
    {
        std::vector<float> scratch;
        std::vector<float>& out = answers != nullptr ? *answers : scratch;
        const std::size_t first = out.size();
        for (const assets::utility_consideration& consideration : option.considerations)
        {
            out.push_back(score_consideration(consideration, context));
        }
        return assets::combine_utility_scores(std::span<const float>{out}.subspan(first), option.weight);
    }

    std::vector<float> score_options(std::span<const assets::utility_option> options, const utility_context& context)
    {
        std::vector<float> scores;
        scores.reserve(options.size());
        for (const assets::utility_option& option : options)
        {
            scores.push_back(score_option(option, context));
        }
        return scores;
    }

    std::optional<std::size_t> best_option(std::span<const float> scores) noexcept
    {
        std::optional<std::size_t> best;
        for (std::size_t index = 0; index < scores.size(); ++index)
        {
            if (scores[index] > 0.0f && (!best.has_value() || scores[index] > scores[*best]))
            {
                best = index;
            }
        }
        return best;
    }

    std::size_t utility_selection::choose(std::span<const float> scores, float hysteresis, float cooldown, double now)
    {
        std::size_t best = none;
        for (std::size_t index = 0; index < scores.size(); ++index)
        {
            if (scores[index] > 0.0f && (best == none || scores[index] > scores[best]))
            {
                best = index;
            }
        }
        if (m_chosen != none && m_chosen < scores.size() && scores[m_chosen] > 0.0f)
        {
            const bool cooling = now - m_chosen_at < static_cast<double>(cooldown);
            if (cooling || best == m_chosen || scores[best] <= scores[m_chosen] + hysteresis)
            {
                return m_chosen;
            }
        }
        if (best != m_chosen)
        {
            m_chosen = best;
            m_chosen_at = now;
        }
        return m_chosen;
    }

    void utility_selection::hold(std::size_t index, double since) noexcept
    {
        m_chosen = index;
        m_chosen_at = since;
    }

    void utility_selection::reset() noexcept
    {
        m_chosen = none;
        m_chosen_at = 0.0;
    }
} // namespace runtime::ai
