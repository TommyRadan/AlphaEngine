// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/accessibility_bridge.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/ui_pointer.hpp>

namespace runtime
{
    namespace
    {
        namespace ui = rendering_engine::ui;

        // Whether two nodes tell a reader the same in themselves: everything but their place in the tree.
        bool same_content(const accessibility_node& a, const accessibility_node& b)
        {
            return a.role == b.role && a.name == b.name && a.description == b.description && a.value == b.value &&
                   a.has_range == b.has_range && a.number == b.number && a.min == b.min && a.max == b.max &&
                   a.step == b.step && a.disabled == b.disabled && a.focused == b.focused && a.selected == b.selected &&
                   a.checked == b.checked && a.expanded == b.expanded && a.focusable == b.focusable &&
                   a.widget == b.widget && a.bounds_min == b.bounds_min && a.bounds_max == b.bounds_max;
        }

        std::uint64_t focused_id(const accessibility_tree& tree)
        {
            return tree.focused < tree.nodes.size() ? tree.nodes[tree.focused].id : 0;
        }

        std::vector<std::uint64_t> ids_of(const accessibility_tree& tree, const std::vector<std::size_t>& indices)
        {
            std::vector<std::uint64_t> out;
            out.reserve(indices.size());
            for (const std::size_t index : indices)
            {
                out.push_back(tree.nodes[index].id);
            }
            return out;
        }

        // Node @p index of @p tree as an update carries it, its place by id.
        accessibility_update_node update_node(const accessibility_tree& tree, std::size_t index)
        {
            const accessibility_node& node = tree.nodes[index];
            accessibility_update_node out;
            out.node = node;
            out.parent = node.parent < tree.nodes.size() ? tree.nodes[node.parent].id : 0;
            out.children = ids_of(tree, node.children);
            return out;
        }

        // Whether node @p a of @p before and node @p b of @p after stand in the same place by id.
        bool same_place(const accessibility_tree& before,
                        const accessibility_node& a,
                        const accessibility_tree& after,
                        const accessibility_node& b)
        {
            const std::uint64_t parent_a = a.parent < before.nodes.size() ? before.nodes[a.parent].id : 0;
            const std::uint64_t parent_b = b.parent < after.nodes.size() ? after.nodes[b.parent].id : 0;
            if (parent_a != parent_b || a.children.size() != b.children.size())
            {
                return false;
            }
            for (std::size_t i = 0; i < a.children.size(); ++i)
            {
                if (before.nodes[a.children[i]].id != after.nodes[b.children[i]].id)
                {
                    return false;
                }
            }
            return true;
        }

        // A text as one line of the log: a line break written as a space.
        std::string one_line(std::string_view text)
        {
            std::string out{text};
            std::replace_if(out.begin(), out.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
            return out;
        }

        std::string_view action_name(accessibility_action_kind kind)
        {
            switch (kind)
            {
            case accessibility_action_kind::press:
                return "press";
            case accessibility_action_kind::focus:
                return "focus";
            case accessibility_action_kind::set_value:
                return "set_value";
            case accessibility_action_kind::increment:
                return "increment";
            case accessibility_action_kind::decrement:
                return "decrement";
            case accessibility_action_kind::show_menu:
                return "show_menu";
            }
            return "press";
        }
    } // namespace

    std::string_view accessibility_politeness_name(accessibility_politeness politeness)
    {
        return politeness == accessibility_politeness::assertive ? "assertive" : "polite";
    }

    accessibility_bridge::~accessibility_bridge() = default;

    void accessibility_bridge::begin_frame(std::uint64_t /*frame*/) {}

    void accessibility_bridge::take_actions(std::vector<accessibility_action>& /*out*/) {}

    accessibility_update diff_accessibility_trees(const accessibility_tree& before, const accessibility_tree& after)
    {
        accessibility_update out;
        out.revision = after.revision;
        out.focused = focused_id(after);
        out.roots = ids_of(after, after.roots);
        out.roots_changed = out.roots != ids_of(before, before.roots);
        std::unordered_map<std::uint64_t, std::size_t> earlier;
        earlier.reserve(before.nodes.size());
        for (std::size_t index = 0; index < before.nodes.size(); ++index)
        {
            earlier.emplace(before.nodes[index].id, index);
        }
        std::unordered_set<std::uint64_t> kept;
        kept.reserve(after.nodes.size());
        for (std::size_t index = 0; index < after.nodes.size(); ++index)
        {
            const accessibility_node& node = after.nodes[index];
            kept.insert(node.id);
            const auto found = earlier.find(node.id);
            if (found == earlier.end())
            {
                out.added.push_back(update_node(after, index));
                continue;
            }
            // Compared in place: a node is copied only into the update, when it changed.
            const accessibility_node& was = before.nodes[found->second];
            if (!same_content(was, node) || !same_place(before, was, after, node))
            {
                out.changed.push_back(update_node(after, index));
            }
        }
        for (const accessibility_node& node : before.nodes)
        {
            if (!kept.contains(node.id))
            {
                out.removed.push_back(node.id);
            }
        }
        return out;
    }

    std::string describe_accessibility_node(const accessibility_node& node)
    {
        std::vector<std::string> parts;
        if (!node.name.empty())
        {
            parts.push_back(node.name);
        }
        parts.emplace_back(accessibility_role_name(node.role));
        if (!node.value.empty())
        {
            parts.push_back(node.value);
        }
        if (node.role == accessibility_role::checkbox)
        {
            parts.emplace_back(node.checked ? "checked" : "not checked");
        }
        if (node.role == accessibility_role::combo_box && node.expanded)
        {
            parts.emplace_back("expanded");
        }
        if (node.selected && (node.role == accessibility_role::tab || node.role == accessibility_role::option))
        {
            parts.emplace_back("selected");
        }
        if (node.disabled)
        {
            parts.emplace_back("disabled");
        }
        std::string out;
        for (const std::string& part : parts)
        {
            if (!out.empty())
            {
                out += ", ";
            }
            out += part;
        }
        return out;
    }

    accessibility_log_bridge::accessibility_log_bridge(const std::filesystem::path& path)
        : m_out(path, std::ios::out | std::ios::trunc)
    {
    }

    void accessibility_log_bridge::write_node(std::string_view what, const accessibility_update_node& entry)
    {
        const accessibility_node& node = entry.node;
        m_out << "frame " << m_frame << ": " << what << ' ' << accessibility_role_name(node.role) << " '"
              << one_line(node.name) << "'";
        if (!node.value.empty())
        {
            m_out << " value '" << one_line(node.value) << "'";
        }
        m_out << " (" << node.widget << ") at " << node.bounds_min.x << ',' << node.bounds_min.y << ' '
              << node.bounds_max.x << ',' << node.bounds_max.y << " children " << entry.children.size() << '\n';
    }

    void accessibility_log_bridge::update(const accessibility_update& update)
    {
        for (const accessibility_update_node& node : update.added)
        {
            write_node("add", node);
        }
        for (const accessibility_update_node& node : update.changed)
        {
            write_node("change", node);
        }
        for (const std::uint64_t id : update.removed)
        {
            m_out << "frame " << m_frame << ": remove " << id << '\n';
        }
        if (update.focus_moved)
        {
            m_out << "frame " << m_frame << ": focus " << update.focused << '\n';
        }
        m_out.flush();
    }

    void accessibility_log_bridge::announce(std::string_view text, accessibility_politeness politeness)
    {
        m_out << "frame " << m_frame << ": announce " << accessibility_politeness_name(politeness) << ": "
              << one_line(text) << '\n';
        m_out.flush();
    }

    void accessibility_service::add_bridge(std::shared_ptr<accessibility_bridge> bridge)
    {
        if (bridge != nullptr)
        {
            m_bridges.push_back({std::move(bridge), false, ++m_next_entry});
        }
    }

    void accessibility_service::for_each_bridge(
        const std::function<void(const std::shared_ptr<accessibility_bridge>& bridge)>& visit) const
    {
        for (const bridge_entry& entry : m_bridges)
        {
            visit(entry.bridge);
        }
    }

    void accessibility_service::remove_bridge(const accessibility_bridge* bridge)
    {
        std::erase_if(m_bridges, [bridge](const bridge_entry& entry) { return entry.bridge.get() == bridge; });
    }

    void accessibility_service::announce(std::string text, accessibility_politeness politeness)
    {
        if (m_bridges.empty())
        {
            return;
        }
        if (m_announcements.size() >= max_announcements)
        {
            m_announcements.erase(m_announcements.begin());
        }
        m_announcements.emplace_back(std::move(text), politeness);
    }

    void accessibility_service::update(scene_manager& scenes,
                                       const ui_screens* screens,
                                       const localization* strings,
                                       ui_pointer* pointer)
    {
        if (m_bridges.empty())
        {
            return;
        }
        ++m_frame;
        // The bridges as they are now, walked from a copy that keeps them
        // alive, so a bridge's call may add or remove one, itself too: a bridge
        // added waits for the next update, and one removed hears nothing more
        // of this one. An entry is known by its serial, so a bridge removed and
        // added again in one walk is a new entry, which gets the whole tree at
        // the next update.
        std::vector<bridge_entry> walk = m_bridges;
        for (bridge_entry& entry : m_bridges)
        {
            entry.primed = true;
        }
        const auto held = [this](const bridge_entry& walked)
        {
            return std::any_of(m_bridges.begin(),
                               m_bridges.end(),
                               [&walked](const bridge_entry& entry) { return entry.serial == walked.serial; });
        };
        // Taken out of the queue first, so an announcement made from any of a
        // bridge's calls, begin_frame's among them, waits for the next update.
        std::vector<std::pair<std::string, accessibility_politeness>> announcements;
        announcements.swap(m_announcements);
        for (const bridge_entry& entry : walk)
        {
            if (held(entry))
            {
                entry.bridge->begin_frame(m_frame);
            }
        }

        std::vector<accessibility_target> targets;
        accessibility_tree tree = collect_accessibility_tree(scenes, screens, strings, &targets);
        const bool changed = tree.revision != m_tree.revision;
        accessibility_update update = changed ? diff_accessibility_trees(m_tree, tree) : accessibility_update{};
        update.revision = tree.revision;
        update.focused = focused_id(tree);
        update.focus_moved = update.focused != m_focused;
        // The engine's own announcement of a move of the focus, ahead of what was queued this frame.
        if (update.focus_moved && update.focused != 0)
        {
            announcements.insert(
                announcements.begin(),
                {describe_accessibility_node(tree.nodes[tree.focused]), accessibility_politeness::polite});
        }
        // The tree is the service's before any bridge is called, so one that reads it sees what it is told.
        m_tree = std::move(tree);
        m_targets = std::move(targets);
        m_focused = update.focused;
        // The whole tree, made only for a bridge that has not had it.
        std::optional<accessibility_update> whole;
        for (const bridge_entry& entry : walk)
        {
            if (!held(entry))
            {
                continue;
            }
            if (!entry.primed)
            {
                if (!whole)
                {
                    whole = diff_accessibility_trees(accessibility_tree{}, m_tree);
                }
                accessibility_update first = *whole;
                first.focused = update.focused;
                first.focus_moved = update.focused != 0;
                if (!first.empty())
                {
                    entry.bridge->update(first);
                }
            }
            else if (!update.empty())
            {
                entry.bridge->update(update);
            }
            for (const auto& [text, politeness] : announcements)
            {
                if (!held(entry))
                {
                    break;
                }
                entry.bridge->announce(text, politeness);
            }
        }

        std::vector<accessibility_action> actions;
        for (const bridge_entry& entry : walk)
        {
            if (held(entry))
            {
                entry.bridge->take_actions(actions);
            }
        }
        for (const accessibility_action& action : actions)
        {
            apply(action, pointer);
        }
    }

    void accessibility_service::apply(const accessibility_action& action, ui_pointer* pointer)
    {
        const auto found = std::find_if(m_tree.nodes.begin(),
                                        m_tree.nodes.end(),
                                        [&action](const accessibility_node& node) { return node.id == action.node; });
        const auto index = static_cast<std::size_t>(found - m_tree.nodes.begin());
        if (found == m_tree.nodes.end() || index >= m_targets.size() || m_targets[index].document == nullptr)
        {
            LOG_DBG("accessibility: a reader's %s on node %llu, which the tree does not hold, did nothing",
                    std::string{action_name(action.kind)}.c_str(),
                    static_cast<unsigned long long>(action.node));
            return;
        }
        const accessibility_node& node = *found;
        ui_document_state& document = *m_targets[index].document;
        ui_document_state::widget_entry* entry = document.find(m_targets[index].widget);
        if (entry == nullptr || node.disabled)
        {
            return;
        }
        switch (action.kind)
        {
        case accessibility_action_kind::press:
            document.click(*entry);
            break;
        case accessibility_action_kind::focus:
            if (pointer != nullptr && node.focusable)
            {
                pointer->focus(entry->node);
            }
            break;
        case accessibility_action_kind::set_value:
            if (node.has_range)
            {
                (void)document.set_value(*entry, std::clamp(action.value, node.min, node.max));
            }
            break;
        case accessibility_action_kind::increment:
        case accessibility_action_kind::decrement:
            if (node.has_range)
            {
                // A step of the widget's own, else a tenth of its range.
                const float step = node.step > 0.0f ? node.step : (node.max - node.min) / 10.0f;
                const float sign = action.kind == accessibility_action_kind::increment ? 1.0f : -1.0f;
                // From the value as it is now, which an earlier action of the same frame may have moved.
                (void)document.set_value(*entry, std::clamp(document.value(*entry) + sign * step, node.min, node.max));
            }
            break;
        case accessibility_action_kind::show_menu:
            if (entry->kind == ui::widget_kind::dropdown)
            {
                document.set_open(*entry, true);
            }
            break;
        }
    }
} // namespace runtime
