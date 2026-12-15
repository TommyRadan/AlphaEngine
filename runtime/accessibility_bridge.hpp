// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file accessibility_bridge.hpp
 * @brief The one interface between the engine and a screen reader: what
 *        changed in the accessibility tree (runtime/ui_accessibility.hpp),
 *        where the focus went, what to announce, and the reader's own actions
 *        coming back.
 *
 * A @ref accessibility_bridge is what a platform's screen reader plugs into
 * (an AccessKit adapter), or a sink that writes what a reader would be told
 * (@ref accessibility_log_bridge, a test's). The engine's
 * @ref accessibility_service, owned as @c engine::accessibility, drives every
 * bridge it holds once per drawn frame, after the render extraction has laid
 * the UI out:
 *
 * - **Updates.** It collects the tree of every document shown and hands each
 *   bridge what changed since the frame before (@ref accessibility_update:
 *   the nodes added, those whose content or place changed, the ids removed,
 *   the roots and the focused node), nothing while the tree's revision stands
 *   still. Every node it carries names its parent and its children by id, so
 *   a bridge keeps the whole structure from its updates alone: a list that
 *   gains, loses or reorders a row is itself a changed node, with its new
 *   children's ids. A bridge added later gets the whole tree first, as nodes
 *   added. The service's own tree (@ref accessibility_service::tree) is the
 *   new one while the bridges are called.
 * - **The engine's bridges and a game's.** The engine holds the bridges in
 *   @c engine_services::accessibility, where a game adds a reader of its own
 *   (@c alpha::accessibility_bridge, <alpha/ui.hpp>).
 * - **Announcements.** @ref accessibility_service::announce (Lua's
 *   @c accessibility.announce) queues a text with its politeness, polite
 *   (said when the reader is idle) or assertive (said at once), and the next
 *   update hands it to every bridge, at most
 *   @ref accessibility_service::max_announcements waiting (the oldest dropped
 *   while no frame is drawn). The engine announces a move of the focus
 *   itself, politely: the focused node's name, role, value and states
 *   (@ref describe_accessibility_node).
 * - **Actions.** Each bridge is asked for the actions its reader took
 *   (@ref accessibility_bridge::take_actions): a press clicks the node's
 *   widget, a focus focuses it, a value moves a slider or a progress bar, an
 *   increment or decrement steps one, and showing the menu opens a dropdown,
 *   as the UI's own pointer and navigation would. An action on a node the tree
 *   no longer holds, or one its widget cannot take, does nothing.
 *
 * With no bridge the service does nothing a frame. The engine adds a log
 * bridge when the @c accessibility.log setting names a file
 * (@c --accessibility-log, @c ALPHAENGINE_ACCESSIBILITY_LOG): frame by frame,
 * one line per node added, changed or removed, per move of the focus and per
 * announcement, so a smoke run checks what a reader was told.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <runtime/ui_accessibility.hpp>

namespace runtime
{
    class localization;
    struct scene_manager;
    class ui_screens;
    struct ui_pointer;

    /** @brief How a reader says an announcement: when it is idle, or at once. */
    enum class accessibility_politeness
    {
        polite,
        assertive,
    };

    /** @brief The name scripts and logs give @p politeness: @c "polite" or @c "assertive". */
    ALPHA_API std::string_view accessibility_politeness_name(accessibility_politeness politeness);

    /** @brief What a reader asks of a node. */
    enum class accessibility_action_kind
    {
        press,
        focus,
        set_value,
        increment,
        decrement,
        show_menu,
    };

    /** @brief A reader's action on the node @ref node (an @ref accessibility_node::id). */
    struct accessibility_action
    {
        accessibility_action_kind kind{accessibility_action_kind::press};
        std::uint64_t node{0};
        /** @brief The value a @c set_value action sets. */
        float value{0.0f};
    };

    /**
     * @brief A node as an update carries it: its content and its place in the
     *        tree by id, so a bridge rebuilds the structure from its updates
     *        alone. The node's own @c parent and @c children are indices into
     *        the service's tree (@ref accessibility_service::tree), which a
     *        bridge need not read: @ref parent and @ref children name the
     *        same by id.
     */
    struct accessibility_update_node
    {
        accessibility_node node;
        /** @brief The parent's id; 0 for a root. */
        std::uint64_t parent{0};
        /** @brief The children's ids, in order. */
        std::vector<std::uint64_t> children;
    };

    /** @brief What changed in the tree since a bridge's last update. */
    struct accessibility_update
    {
        /** @brief The nodes the tree did not hold before, in tree order. */
        std::vector<accessibility_update_node> added;
        /**
         * @brief The nodes whose content or place changed (a name, a value, a
         *        state, their bounds to the pixel, their parent, their
         *        children's ids or their order), in tree order: a list that
         *        gains, loses or reorders a row is among them.
         */
        std::vector<accessibility_update_node> changed;
        /** @brief The ids of the nodes the tree no longer holds. */
        std::vector<std::uint64_t> removed;
        /** @brief The ids of the tree's roots, in order, as they are after the update. */
        std::vector<std::uint64_t> roots;
        /** @brief Whether @ref roots changed since the last update. */
        bool roots_changed{false};
        /** @brief The focused node's id; 0 for none. */
        std::uint64_t focused{0};
        /** @brief Whether the focus moved to @ref focused since the last update. */
        bool focus_moved{false};
        /** @brief The tree's revision after the update. */
        std::uint64_t revision{0};

        /** @brief Whether the update carries nothing. */
        bool empty() const noexcept
        {
            return added.empty() && changed.empty() && removed.empty() && !roots_changed && !focus_moved;
        }
    };

    /**
     * @brief What a screen reader plugs into (see the file comment). Its
     *        calls come on the main thread, once per drawn frame at most.
     *
     * A bridge that a game module library adds belongs to something of the
     * library's that removes it as it goes (a component's @c on_disable, say):
     * a bridge whose code is the library's holds the library, and a hot reload
     * is refused while one is held.
     */
    class ALPHA_API accessibility_bridge
    {
    public:
        virtual ~accessibility_bridge();

        /** @brief Starts the service's update numbered @p frame, before anything else of it reaches the bridge. */
        virtual void begin_frame(std::uint64_t frame);

        /** @brief Takes what changed in the tree since the last update; called only when something did. */
        virtual void update(const accessibility_update& update) = 0;

        /** @brief Has the reader say @p text, as @p politeness asks. */
        virtual void announce(std::string_view text, accessibility_politeness politeness) = 0;

        /**
         * @brief Appends to @p out the actions the reader took since the last
         *        call; none by default. A platform's reader asks on a thread of
         *        its own (UI Automation, AT-SPI): the bridge queues those
         *        requests under a lock of its own and hands them over here, on
         *        the main thread.
         */
        virtual void take_actions(std::vector<accessibility_action>& out);
    };

    /**
     * @brief What changed from @p before to @p after, as an update with no
     *        focus move: the nodes of @p after whose id @p before lacks, those
     *        whose content differs or whose parent's id or children's ids
     *        (their order too) differ, and the ids @p before held and @p after
     *        does not. A node's place among the indices is no change in itself.
     */
    ALPHA_API accessibility_update diff_accessibility_trees(const accessibility_tree& before,
                                                            const accessibility_tree& after);

    /**
     * @brief What a reader says of @p node as the focus reaches it: its name,
     *        its role, its value and its states, comma-separated, the empty
     *        ones left out ("Volume, slider, 5"; "Sound, checkbox, checked").
     */
    ALPHA_API std::string describe_accessibility_node(const accessibility_node& node);

    /**
     * @brief Writes what a reader would be told to a file, a line per node
     *        added, changed or removed, per move of the focus and per
     *        announcement, each led by the frame it came in
     *        (@c "frame 12: announce polite: Volume, slider, 7").
     */
    class ALPHA_API accessibility_log_bridge final : public accessibility_bridge
    {
    public:
        /** @brief Opens @p path for writing; @ref is_open says whether it could. */
        explicit accessibility_log_bridge(const std::filesystem::path& path);

        bool is_open() const noexcept
        {
            return m_out.is_open();
        }

        void begin_frame(std::uint64_t frame) override
        {
            m_frame = frame;
        }

        void update(const accessibility_update& update) override;
        void announce(std::string_view text, accessibility_politeness politeness) override;

    private:
        void write_node(std::string_view what, const accessibility_update_node& entry);

        std::ofstream m_out;
        std::uint64_t m_frame{0};
    };

    /**
     * @brief The engine's driver of its bridges (see the file comment), owned
     *        as @c engine::accessibility; device-free, so a test drives it
     *        over its own scenes. Main-thread only, as the scenes it reads are.
     */
    class ALPHA_API accessibility_service
    {
    public:
        /** @brief Adds @p bridge, which gets the whole tree as added nodes at the next update. */
        void add_bridge(std::shared_ptr<accessibility_bridge> bridge);

        /**
         * @brief Removes every entry that holds @p bridge, one added more than
         *        once among them; nothing for one it does not hold. From
         *        inside a bridge's own call too, itself among them: the removed
         *        bridge hears nothing more of that update, and one added there,
         *        the same bridge added again included, gets the whole tree at
         *        the next.
         */
        void remove_bridge(const accessibility_bridge* bridge);

        /** @brief Calls @p visit with each bridge it holds, for a check of whose code they are. */
        void
        for_each_bridge(const std::function<void(const std::shared_ptr<accessibility_bridge>& bridge)>& visit) const;

        /** @brief How many bridges it holds. */
        std::size_t bridge_count() const noexcept
        {
            return m_bridges.size();
        }

        /**
         * @brief Queues @p text for every bridge to announce at the next update;
         *        nothing without a bridge; from any of a bridge's own calls, at the
         *        update after. At most @ref max_announcements wait,
         *        the oldest dropped first, so the lines queued while no frame is
         *        drawn (a minimised window, a headless run) do not pile up.
         */
        void announce(std::string text, accessibility_politeness politeness = accessibility_politeness::polite);

        /** @brief The most announcements that wait for an update. */
        static constexpr std::size_t max_announcements = 8;

        /**
         * @brief Collects the tree of @p scenes (without what a modal screen of
         *        @p screens covers, in @p strings' locale), hands each bridge
         *        what changed and the announcements queued, announces a move of
         *        the focus, then applies the actions the bridges took, focusing
         *        through @p pointer where it is given. Nothing without a bridge.
         */
        void update(scene_manager& scenes, const ui_screens* screens, const localization* strings, ui_pointer* pointer);

        /** @brief The tree the last update collected. */
        const accessibility_tree& tree() const noexcept
        {
            return m_tree;
        }

        /** @brief How many updates ran with a bridge, which the log bridge leads its lines with. */
        std::uint64_t frame() const noexcept
        {
            return m_frame;
        }

    private:
        struct bridge_entry
        {
            std::shared_ptr<accessibility_bridge> bridge;
            // Whether it has had the whole tree yet.
            bool primed{false};
            // Which addition it is, unique for the service's life.
            std::uint64_t serial{0};
        };

        void apply(const accessibility_action& action, ui_pointer* pointer);

        std::vector<bridge_entry> m_bridges;
        std::uint64_t m_next_entry{0};
        std::vector<std::pair<std::string, accessibility_politeness>> m_announcements;
        accessibility_tree m_tree;
        std::vector<accessibility_target> m_targets;
        std::uint64_t m_focused{0};
        std::uint64_t m_frame{0};
    };
} // namespace runtime
