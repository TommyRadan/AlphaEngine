// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ai_recorder.hpp
 * @brief The AI recorder: what each AI agent did, frame by frame, kept as
 *        changes over the last seconds of a run, any frame's state rebuilt
 *        from them, written to and read from a file.
 *
 * **What it keeps.** For each agent (a node with a behaviour tree, a state
 * tree, a perception component or a navigation agent, or one game code
 * logged about) and each frame it captures, an @ref agent_snapshot: the
 * behaviour tree's active path, its nodes' statuses and its blackboard, the
 * state tree's active states (its blackboard when it has no behaviour
 * tree), the target perception sees, and the navigation agent's
 * destination and path; and what happened on that frame, as
 * @ref recorded_entry lines (what perception saw and lost and heard, an
 * environment query's answer, a smart object claimed, used or released,
 * the behaviour trees' @c log task, a game's own lines) and
 * @ref recorded_shape shapes (a query's candidates, a game's own). Each
 * frame keeps only what changed for each agent since the frame before
 * (@ref agent_delta), so a frame where nothing changed costs nothing, and
 * @ref ai_recording::frame_of rebuilds any frame's state from them.
 *
 * **The ring buffer.** A recording holds the frames of the last
 * @ref ai_recorder::seconds of game time: the oldest go first, their
 * changes folded into each agent's @ref agent_track::base, the state before
 * the oldest frame kept.
 *
 * **Categories** (@ref record_category) are switched on and off
 * (@ref ai_recorder::set_categories); a category that is off leaves its
 * part of the snapshot empty and drops its entries and shapes.
 *
 * **Files.** @ref ai_recording::to_json and @ref ai_recording::from_json
 * write and read a recording as JSON (@ref ai_recording_format), what the
 * engine writes with @c --ai-record <file> as the run ends and a tool opens
 * to scrub through afterwards.
 *
 * The engine owns one in tools builds (@c engine::ai_recorder,
 * @c engine_services::ai_recorder), captured by its @c ai_recorder system
 * after the AI has run each frame of game time; elsewhere that pointer is
 * null and @ref record_log and @ref record_shape do nothing.
 * Main-thread-only, as the scenes are.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <runtime/ai/behavior_tree.hpp>

namespace runtime
{
    struct node;
    struct scene_manager;
} // namespace runtime

namespace runtime::ai
{
    struct query_result;
    struct smart_object_event;

    /** @brief What a recorder keeps (see the file notes). */
    enum class record_category : std::uint8_t
    {
        /** @brief A behaviour tree's active path, statuses and blackboard. */
        tree,
        /** @brief A state tree's active states. */
        state_tree,
        /** @brief What perception sees and hears. */
        perception,
        /** @brief A navigation agent's destination and path. */
        navigation,
        /** @brief Environment query answers. */
        queries,
        /** @brief Smart object claims, uses and releases. */
        smart_objects,
        /** @brief Lines logged about an agent. */
        log,
        /** @brief Shapes drawn for an agent. */
        shapes,
    };

    /** @brief How many categories there are. */
    inline constexpr std::size_t record_category_count = 8;

    /** @brief A set of categories, one bit each, by their value. */
    using record_categories = std::uint32_t;

    /** @brief Every category. */
    inline constexpr record_categories all_record_categories = (1u << record_category_count) - 1u;

    /** @brief The bit of @p category in a set. */
    constexpr record_categories record_bit(record_category category) noexcept
    {
        return 1u << static_cast<unsigned>(category);
    }

    /** @brief The name of @p category: @c "tree", @c "state_tree", @c "perception", ... */
    ALPHA_API std::string_view record_category_name(record_category category) noexcept;

    /** @brief The category named @p name, or none. */
    ALPHA_API std::optional<record_category> record_category_from_name(std::string_view name) noexcept;

    /** @brief A node a blackboard held, kept as its name. */
    struct recorded_node
    {
        std::string name;

        bool operator==(const recorded_node&) const = default;
    };

    /** @brief A blackboard value as a recording keeps it: a node as its name. */
    using recorded_value = std::variant<std::monostate, bool, double, std::string, core::math::vec3, recorded_node>;

    /** @brief @p value as a recording keeps it. */
    ALPHA_API recorded_value record_value(const blackboard_value& value);

    /** @brief @p value as a tool shows it, as @c runtime::ai::describe shows a blackboard's. */
    ALPHA_API std::string describe(const recorded_value& value);

    /** @brief A line of what happened to an agent on a frame. */
    struct recorded_entry
    {
        record_category category{record_category::log};
        std::string text;

        bool operator==(const recorded_entry&) const = default;
    };

    /** @brief A shape drawn for an agent on a frame, in world space. */
    struct recorded_shape
    {
        enum class kind : std::uint8_t
        {
            /** @brief A line from @ref from to @ref to. */
            line,
            /** @brief A sphere of @ref radius at @ref from. */
            sphere,
            /** @brief A point at @ref from. */
            point,
            /** @brief @ref text at @ref from. */
            text,
        };

        kind shape{kind::point};
        core::math::dvec3 from{};
        core::math::dvec3 to{};
        float radius{0.0f};
        core::math::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
        std::string text;

        bool operator==(const recorded_shape&) const = default;
    };

    /** @brief An agent's state on a frame (see the file notes). */
    struct agent_snapshot
    {
        /** @brief The behaviour tree's running nodes from the root down, by index. */
        std::vector<std::uint32_t> tree_path;
        /** @brief Each behaviour tree node's last status, indexed as the tree's nodes. */
        std::vector<status> tree_statuses;
        /** @brief The blackboard: the behaviour tree's, else the state tree's. */
        std::map<std::string, recorded_value, std::less<>> blackboard;
        /** @brief The state tree's active states from the root down, by name. */
        std::vector<std::string> states;
        /** @brief The nearest target perception sees, by name; empty for none. */
        std::string target;
        /** @brief Where the navigation agent goes, when it has a destination. */
        std::optional<core::math::dvec3> destination;
        /** @brief The navigation agent's path to it, its corners in order; empty for none. */
        std::vector<core::math::dvec3> path;

        bool operator==(const agent_snapshot&) const = default;
    };

    /** @brief What changed for an agent on a frame, and what happened on it. */
    struct agent_delta
    {
        /** @brief The frame (@ref ai_recording::frames). */
        std::uint64_t frame{0};
        std::optional<std::vector<std::uint32_t>> tree_path;
        /** @brief The nodes whose status changed, by index, with their new status. */
        std::vector<std::pair<std::uint32_t, status>> tree_statuses;
        /** @brief The tree's node count when it changed (a tree replaced); none when it did not. */
        std::optional<std::uint32_t> tree_size;
        /** @brief The keys whose value changed, with the new value; none for a key erased. */
        std::vector<std::pair<std::string, std::optional<recorded_value>>> blackboard;
        std::optional<std::vector<std::string>> states;
        std::optional<std::string> target;
        /** @brief The destination when it changed; an empty one when it went. */
        std::optional<std::optional<core::math::dvec3>> destination;
        std::optional<std::vector<core::math::dvec3>> path;
        std::vector<recorded_entry> entries;
        std::vector<recorded_shape> shapes;

        /** @brief Whether it holds no change and nothing that happened. */
        ALPHA_API bool empty() const noexcept;

        bool operator==(const agent_delta&) const = default;
    };

    /** @brief What changed from @p before to @p after, at @p frame (no entries or shapes). */
    ALPHA_API agent_delta diff(const agent_snapshot& before, const agent_snapshot& after, std::uint64_t frame);

    /** @brief @p snapshot with @p delta's changes made. */
    ALPHA_API void apply(agent_snapshot& snapshot, const agent_delta& delta);

    /** @brief An agent a recording follows. */
    struct recorded_agent
    {
        /** @brief Its id in the recording, from 1, in the order it was first seen. */
        std::uint32_t id{0};
        /** @brief Its node's name. */
        std::string name;
        /** @brief The asset reference of the behaviour tree it ran, or empty (a tree made in code, or none). */
        std::string tree;
        /** @brief The asset reference of the state tree it ran, or empty. */
        std::string state_tree;

        bool operator==(const recorded_agent&) const = default;
    };

    /** @brief One agent's recording: its state before the first frame kept, and its changes since. */
    struct agent_track
    {
        recorded_agent agent;
        /** @brief Its state before the oldest frame kept. */
        agent_snapshot base;
        /** @brief Its changes, frame by frame, oldest first; a frame where nothing changed has none. */
        std::deque<agent_delta> deltas;

        bool operator==(const agent_track&) const = default;
    };

    /** @brief An agent's state on a frame and what happened on it. */
    struct agent_frame
    {
        agent_snapshot state;
        std::vector<recorded_entry> entries;
        std::vector<recorded_shape> shapes;
    };

    /** @brief The format name a recording file carries. */
    inline constexpr std::string_view ai_recording_format = "alphaengine.ai_recording";

    /** @brief The version of the recording file this build reads. */
    inline constexpr int ai_recording_version = 1;

    /** @brief A recording: the frames kept and each agent's track (see the file notes). */
    struct ALPHA_API ai_recording
    {
        /** @brief One frame kept: its number, counted from the recording's start, and its game time in seconds. */
        struct frame_info
        {
            std::uint64_t frame{0};
            double seconds{0.0};

            bool operator==(const frame_info&) const = default;
        };

        /** @brief The frames kept, oldest first. */
        std::deque<frame_info> frames;
        /** @brief Each agent's track, by id order. */
        std::vector<agent_track> agents;

        /** @brief The track of the agent of @p id, or @c nullptr. */
        const agent_track* find(std::uint32_t id) const noexcept;

        /** @brief The track of the first agent named @p name, or @c nullptr. */
        const agent_track* find(std::string_view name) const noexcept;

        /**
         * @brief The agent @p id's state on @p frame, and what happened on it;
         *        none for an agent it lacks or a frame before the oldest kept.
         */
        std::optional<agent_frame> frame_of(std::uint32_t id, std::uint64_t frame) const;

        /**
         * @brief The kept frame nearest @p seconds of game time at or before it
         *        (the oldest one before every frame); none for no frames.
         */
        std::optional<std::uint64_t> frame_at(double seconds) const noexcept;

        /** @brief Drops the frames before @p frame, folding their changes into each agent's base. */
        void drop_before(std::uint64_t frame);

        /** @brief The recording as a file holds it (see the file notes). */
        std::string to_json() const;

        /** @brief Reads a recording file's text; none, with @p error set when non-null, when it is not one. */
        static std::optional<ai_recording> from_json(std::string_view text, std::string* error = nullptr);

        bool operator==(const ai_recording&) const = default;
    };

    /** @brief Captures a recording from the agents of a running game (see the file notes). */
    struct ALPHA_API ai_recorder
    {
        /** @brief The seconds of game time a recording keeps by default. */
        static constexpr double default_seconds = 30.0;

        ai_recorder();
        ~ai_recorder();

        ai_recorder(const ai_recorder&) = delete;
        ai_recorder& operator=(const ai_recorder&) = delete;
        ai_recorder(ai_recorder&&) = delete;
        ai_recorder& operator=(ai_recorder&&) = delete;

        /** @brief Keeps the categories in @p categories alone (see the file notes). */
        void set_categories(record_categories categories) noexcept;

        record_categories categories() const noexcept;

        /** @brief Whether @p category is kept. */
        bool records(record_category category) const noexcept;

        /** @brief Keeps the frames of the last @p seconds of game time, at least one frame. */
        void set_seconds(double seconds) noexcept;

        double seconds() const noexcept;

        /** @brief Stops or resumes capturing; a paused recorder keeps what it holds. */
        void set_paused(bool paused) noexcept;

        bool paused() const noexcept;

        /**
         * @brief Ends a frame @p delta_seconds of game time after the last:
         *        captures every agent of every enabled scene of @p scenes,
         *        with what was logged about each since, then drops the frames
         *        older than @ref seconds. What the engine's @c ai_recorder
         *        system calls.
         */
        void capture(scene_manager& scenes, double delta_seconds);

        /**
         * @brief Ends a frame as @ref capture does, for the agents of
         *        @p agents alone, each with the state @p snapshot_of gives it.
         */
        void capture_agents(std::span<node* const> agents, double delta_seconds);

        /** @brief @p agent's state as it is now: what @ref capture records, within the categories kept. */
        agent_snapshot snapshot_of(node& agent) const;

        /** @brief Logs @p text about @p agent on the frame being captured. */
        void log(node& agent, std::string text, record_category category = record_category::log);

        /** @brief Draws @p shape for @p agent on the frame being captured. */
        void shape(node& agent, recorded_shape shape);

        /** @brief Records what a query run for @p owner answered: a line and its candidates as points. */
        void query_finished(node& owner, const query_result& result);

        /** @brief Records a smart object's claim, use or release on its user. */
        void smart_object(const smart_object_event& event);

        /** @brief What it holds. */
        const ai_recording& recording() const noexcept;

        /** @brief The frame being captured: one after the last captured. */
        std::uint64_t frame() const noexcept;

        /** @brief Forgets everything recorded, and every agent. */
        void clear();

        /** @brief Writes @ref recording to @p path; false, with @p error set when non-null, when it cannot. */
        bool save(const std::string& path, std::string* error = nullptr) const;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };

    /** @brief Logs @p text about @p agent to its engine's recorder; nothing outside tools builds or without one. */
    ALPHA_API void record_log(node& agent, std::string text);

    /** @brief Draws @p shape for @p agent in its engine's recorder; nothing outside tools builds or without one. */
    ALPHA_API void record_shape(node& agent, recorded_shape shape);

    /** @brief Reads the recording file @p path; none, with @p error set when non-null, when it cannot. */
    ALPHA_API std::optional<ai_recording> load_ai_recording(const std::string& path, std::string* error = nullptr);
} // namespace runtime::ai
