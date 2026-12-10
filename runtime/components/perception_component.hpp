// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file perception_component.hpp
 * @brief What an AI agent sees and hears (runtime/ai/perception.hpp), and
 *        what it can be seen as.
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct node;

    namespace ai
    {
        struct perception_world;
    }

    /**
     * @brief Marks its node as something a @ref perception_component sees:
     *        it is looked at @ref aim_height above its node, and seen when a
     *        line of sight reaches that point. Registered as
     *        @c "perceivable".
     */
    struct perceivable_component
    {
        /** @brief How far above its node, in metres, a seer looks at it. */
        float aim_height{1.0f};
    };

    /** @brief How a @ref perception_component sees and hears, and the blackboard keys it writes. */
    struct perception_settings
    {
        /** @brief The furthest it sees, in metres. */
        float sight_range{15.0f};
        /** @brief The width of its field of view, in degrees, about the node's forward (+X) axis. */
        float sight_angle{120.0f};
        /** @brief How far above its node, in metres, it sees from. */
        float eye_height{1.6f};
        /** @brief The furthest it hears, in metres; a noise is heard within its own radius too. */
        float hearing_range{20.0f};
        /** @brief How long, in seconds, it remembers a target it lost and a noise it heard. */
        float memory_seconds{5.0f};
        /** @brief How often, in seconds, it looks: 0 for every frame. */
        float update_interval{0.1f};
        /** @brief The collision layers that block its sight. */
        std::uint32_t sight_layers{0xffffffffu};
        /** @brief The blackboard key the target it sees goes in, as a node; empty for none. */
        std::string target_key{"target"};
        /** @brief The blackboard key where it last saw a target goes in, as a vector; empty for none. */
        std::string last_seen_key{"last_seen"};
        /** @brief The blackboard key where it heard a noise goes in, as a vector; empty for none. */
        std::string heard_key{"heard"};
        /** @brief The blackboard key what made the noise it heard goes in, as a node; empty for none. */
        std::string heard_source_key{"heard_source"};
    };

    /** @brief A target a @ref perception_component sees or remembers. */
    struct perceived_target
    {
        node_handle target;
        /** @brief Whether it saw the target the last time it looked. */
        bool visible{false};
        /** @brief Where it last saw the target (the target's node). */
        core::math::vec3 last_position{};
        /** @brief When it last saw it, in the component's seconds (@ref perception_component::clock). */
        double last_seen{0.0};
        /** @brief How far from the seer's eye it was then, in metres. */
        float last_distance{0.0f};
    };

    /**
     * @brief Gives its node sight and hearing (see runtime/ai/perception.hpp):
     *        the engine's @c perception system looks for the
     *        @ref perceivable_component nodes of its scene and listens to the
     *        noises gameplay emits, and writes what it perceives into the
     *        node's behaviour tree blackboard (or else its state tree's), under the keys its
     *        @ref settings name. Registered as @c "perception"; with the
     *        engine's physics, whose raycasts are its lines of sight.
     */
    struct ALPHA_API perception_component
    {
        perception_component() = default;
        explicit perception_component(perception_settings settings) : m_settings{std::move(settings)} {}

        const perception_settings& settings() const noexcept
        {
            return m_settings;
        }

        /**
         * @brief Replaces the settings; it looks again at its next update,
         *        and a blackboard key the new settings rename is erased.
         */
        void set_settings(perception_settings settings);

        /**
         * @brief The targets it sees or remembers, the most recently seen
         *        first, those seen at the same look the nearest first.
         */
        const std::vector<perceived_target>& targets() const noexcept
        {
            return m_targets;
        }

        /** @brief Whether it saw @p target the last time it looked. */
        bool sees(const node& target) const;

        /** @brief The nearest target it sees, or @c nullptr. */
        node* target() const;

        /**
         * @brief Where it last saw the target it saw last (the nearest it
         *        sees, while it sees one), or @c std::nullopt.
         */
        std::optional<core::math::vec3> last_seen() const;

        /** @brief Where it heard the noise it remembers, or @c std::nullopt. */
        std::optional<core::math::vec3> heard() const;

        /** @brief What made the noise it remembers, or @c nullptr (none, gone, or a noise with no source). */
        node* heard_source() const;

        /** @brief Seconds it has perceived for. */
        double clock() const noexcept
        {
            return m_clock;
        }

        /** @brief Forgets every target and noise; it looks again at its next update. */
        void forget();

    private:
        // The perception world looks and listens for it.
        friend struct ai::perception_world;

        // A blackboard key it writes, the value it last wrote there (nothing
        // for none) and when it perceived that value (negative for none), so
        // it writes a key only when it perceives anew and a tree may clear
        // the key in between.
        struct written_key
        {
            std::string key;
            ai::blackboard_value value;
            double stamp{-1.0};
        };

        perception_settings m_settings;
        std::vector<perceived_target> m_targets;
        std::optional<core::math::vec3> m_heard;
        node_handle m_heard_source;
        double m_heard_at{0.0};
        double m_clock{0.0};
        // Seconds since it last looked; negative until its first update
        // places its looks within the interval (by its node, so seers made
        // together do not all look on one frame).
        double m_since_look{-1.0};
        // Looks at its next update, whatever the interval.
        bool m_look_now{false};
        node_handle m_nearest;
        // The keys it wrote, in the order target, last seen, heard, heard
        // source; and the blackboard it wrote them on.
        std::array<written_key, 4> m_written;
        const ai::blackboard* m_written_board{nullptr};
    };
} // namespace runtime
