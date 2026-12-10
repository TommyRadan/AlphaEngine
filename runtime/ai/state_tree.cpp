// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ai"

#include <runtime/ai/state_tree.hpp>

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/node.hpp>
#if ALPHA_WITH_SCRIPTING
#include <runtime/scripting/script_leaf.hpp>
#endif

namespace runtime::ai
{
    namespace
    {
        // The task a leaf of the tree runs, made the first time it runs.
        struct leaf_slot
        {
            std::unique_ptr<task> made;
            bool tried{false};
            bool running{false};
            status last{status::idle};
            std::uint64_t generation{0};
        };

        struct state_runtime
        {
            std::vector<leaf_slot> tasks;
            std::vector<leaf_slot> conditions;
            // One per transition: a condition transition's condition.
            std::vector<leaf_slot> transitions;
            double entered_at{0.0};
            // The child chosen by utility, for a state that selects by it.
            utility_selection selection;
        };

        // The state trees loaded, by canonical key, while held.
        std::map<std::string, std::weak_ptr<const assets::state_tree>, std::less<>>& loaded_trees()
        {
            static std::map<std::string, std::weak_ptr<const assets::state_tree>, std::less<>> trees;
            return trees;
        }
    } // namespace

    struct state_tree_instance::impl
    {
        std::shared_ptr<const assets::state_tree> tree;
        blackboard board;
        std::vector<state_runtime> states;
        // Each state's score, as the child of a state that selects by utility; negative for never.
        std::vector<float> scores;
        std::vector<leaf_slot> evaluators;
        std::vector<std::uint32_t> path;
        std::vector<std::string> pending_events;
        std::vector<std::string> events;
        double elapsed{0.0};
        std::uint64_t ticks{0};
        std::uint64_t transitions{0};
        bool busy{false};
        bool stop_requested{false};

        // What the tick or stop in progress runs for.
        node* owner{nullptr};
        const engine_services* services{nullptr};
        float delta{0.0f};
        state_tree_instance* self{nullptr};

        task_context context_for(const assets::behavior_tree_node& leaf)
        {
            return task_context{*owner, board, leaf, services, delta, nullptr, self};
        }

        void make(leaf_slot& slot, const assets::behavior_tree_node& leaf)
        {
            slot.tried = true;
            const bool condition = leaf.type == assets::behavior_node_type::condition;
            if (!leaf.script.empty())
            {
#if ALPHA_WITH_SCRIPTING
                std::string error;
                slot.made = scripting::make_script_leaf(services, leaf, condition, error);
                if (!slot.made)
                {
                    LOG_ERR("state tree of '%s': the script %s '%s' does not run: %s",
                            owner->name().c_str(),
                            condition ? "condition" : "task",
                            leaf.script.c_str(),
                            error.c_str());
                }
#else
                LOG_ERR("state tree of '%s': the script leaf '%s' needs the engine's scripting",
                        owner->name().c_str(),
                        leaf.script.c_str());
#endif
                return;
            }
            slot.made = leaf_registry::instance().make(leaf);
            slot.generation = leaf_registry::instance().generation();
            if (!slot.made)
            {
                LOG_ERR("state tree of '%s': no %s is registered as '%s'",
                        owner->name().c_str(),
                        condition ? "condition" : "task",
                        leaf.leaf.c_str());
            }
        }

        // Makes @p slot's task when it has none yet, or when a name nothing
        // was registered under may be now (the registry changed).
        task* task_of(leaf_slot& slot, const assets::behavior_tree_node& leaf)
        {
            if (!slot.tried ||
                (!slot.made && leaf.script.empty() && slot.generation != leaf_registry::instance().generation()))
            {
                make(slot, leaf);
            }
            return slot.made.get();
        }

        // Starts @p slot's task, or updates it while it runs; what it answered.
        status run(leaf_slot& slot, const assets::behavior_tree_node& leaf)
        {
            task* made = task_of(slot, leaf);
            if (made == nullptr)
            {
                slot.running = false;
                slot.last = status::failure;
                return slot.last;
            }
            task_context context = context_for(leaf);
            slot.last = slot.running ? made->update(context) : made->start(context);
            slot.running = slot.last == status::running;
            return slot.last;
        }

        // Whether the condition leaf @p leaf holds.
        bool holds(leaf_slot& slot, const assets::behavior_tree_node& leaf)
        {
            task* made = task_of(slot, leaf);
            if (made == nullptr)
            {
                return false;
            }
            task_context context = context_for(leaf);
            const status answer = made->start(context);
            if (answer == status::running)
            {
                made->stop(context);
            }
            return answer == status::success;
        }

        void stop_slot(leaf_slot& slot, const assets::behavior_tree_node& leaf)
        {
            if (slot.running && slot.made)
            {
                task_context context = context_for(leaf);
                slot.made->stop(context);
            }
            slot.running = false;
        }

        void enter(std::uint32_t index)
        {
            state_runtime& state = states[index];
            const assets::state_tree_state& asset = tree->states[index];
            state.entered_at = elapsed;
            for (leaf_slot& slot : state.tasks)
            {
                slot.running = false;
                slot.last = status::idle;
            }
            for (std::size_t task = 0; task < asset.tasks.size(); ++task)
            {
                run(state.tasks[task], asset.tasks[task]);
            }
        }

        void exit(std::uint32_t index)
        {
            state_runtime& state = states[index];
            const assets::state_tree_state& asset = tree->states[index];
            for (std::size_t task = 0; task < asset.tasks.size(); ++task)
            {
                stop_slot(state.tasks[task], asset.tasks[task]);
            }
        }

        // Selects @p index and a leaf under it, appending them to @p out; false, @p out as it was, when it cannot.
        bool select(std::uint32_t index, std::vector<std::uint32_t>& out)
        {
            const assets::state_tree_state& asset = tree->states[index];
            for (std::size_t condition = 0; condition < asset.conditions.size(); ++condition)
            {
                if (!holds(states[index].conditions[condition], asset.conditions[condition]))
                {
                    return false;
                }
            }
            out.push_back(index);
            if (asset.children.empty())
            {
                return true;
            }
            if (asset.utility_selection)
            {
                if (select_by_utility(index, out))
                {
                    return true;
                }
                out.pop_back();
                return false;
            }
            for (const std::uint32_t child : asset.children)
            {
                if (select(child, out))
                {
                    return true;
                }
            }
            out.pop_back();
            return false;
        }

        // Scores the children of @p index, keeping each score for the live state.
        std::vector<float> score_children(std::uint32_t index)
        {
            const assets::state_tree_state& asset = tree->states[index];
            const utility_context context{*owner, board, services};
            std::vector<float> result(asset.children.size());
            for (std::size_t c = 0; c < asset.children.size(); ++c)
            {
                result[c] = score_option(tree->states[asset.children[c]].utility, context);
                scores[asset.children[c]] = result[c];
            }
            return result;
        }

        // Selects the child of @p index that utility chooses and a leaf under
        // it, or else the next best that can be selected, appending them to @p out.
        bool select_by_utility(std::uint32_t index, std::vector<std::uint32_t>& out)
        {
            const assets::state_tree_state& asset = tree->states[index];
            utility_selection& selection = states[index].selection;
            // A state not active chooses afresh.
            if (std::find(path.begin(), path.end(), index) == path.end())
            {
                selection.reset();
            }
            const std::vector<float> scored = score_children(index);
            const std::size_t choice = selection.choose(scored, asset.hysteresis, asset.cooldown, elapsed);
            std::vector<std::size_t> order;
            for (std::size_t c = 0; c < scored.size(); ++c)
            {
                if (c != choice && scored[c] > 0.0f)
                {
                    order.push_back(c);
                }
            }
            std::stable_sort(
                order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return scored[a] > scored[b]; });
            if (choice != utility_selection::none)
            {
                order.insert(order.begin(), choice);
            }
            for (const std::size_t c : order)
            {
                if (select(asset.children[c], out))
                {
                    if (c != choice)
                    {
                        selection.hold(c, elapsed);
                    }
                    return true;
                }
            }
            selection.reset();
            return false;
        }

        // Moves to the child a state on the active path that selects by
        // utility now chooses, the topmost such state first; whether it did.
        bool reselect_by_utility()
        {
            for (std::size_t depth = 0; depth + 1 < path.size(); ++depth)
            {
                const std::uint32_t index = path[depth];
                const assets::state_tree_state& asset = tree->states[index];
                if (!asset.utility_selection)
                {
                    continue;
                }
                const std::uint32_t active = path[depth + 1];
                const auto found = std::find(asset.children.begin(), asset.children.end(), active);
                const auto active_child = static_cast<std::size_t>(found - asset.children.begin());
                utility_selection& selection = states[index].selection;
                if (selection.chosen() != active_child)
                {
                    selection.hold(active_child, states[active].entered_at);
                }
                const std::vector<float> scored = score_children(index);
                const std::size_t choice = selection.choose(scored, asset.hysteresis, asset.cooldown, elapsed);
                if (choice == utility_selection::none || choice == active_child)
                {
                    selection.hold(active_child, states[active].entered_at);
                    continue;
                }
                if (transition_to(asset.children[choice]))
                {
                    return true;
                }
                selection.hold(active_child, states[active].entered_at);
            }
            return false;
        }

        // Exits the active states from @p keep down, leaf first.
        void exit_from(std::size_t keep)
        {
            while (path.size() > keep)
            {
                const std::uint32_t leaving = path.back();
                exit(leaving);
                path.pop_back();
            }
        }

        // Enters @p chosen's states from @p keep down, making it the active path.
        void enter_from(const std::vector<std::uint32_t>& chosen, std::size_t keep)
        {
            for (std::size_t i = keep; i < chosen.size(); ++i)
            {
                path.push_back(chosen[i]);
                enter(chosen[i]);
            }
        }

        // Takes a transition to @p target when a path from it can be selected.
        bool transition_to(std::uint32_t target)
        {
            std::vector<std::uint32_t> chosen;
            for (std::uint32_t above = tree->states[target].parent; above != assets::no_state;
                 above = tree->states[above].parent)
            {
                chosen.push_back(above);
            }
            std::reverse(chosen.begin(), chosen.end());
            const std::size_t target_depth = chosen.size();
            if (!select(target, chosen))
            {
                return false;
            }
            std::size_t keep = 0;
            while (keep < target_depth && keep < path.size() && path[keep] == chosen[keep])
            {
                ++keep;
            }
            exit_from(keep);
            enter_from(chosen, keep);
            ++transitions;
            return true;
        }

        status state_status(std::uint32_t index) const
        {
            const std::vector<leaf_slot>& tasks = states[index].tasks;
            if (tasks.empty())
            {
                return status::running;
            }
            bool all_succeeded = true;
            for (const leaf_slot& slot : tasks)
            {
                if (slot.last == status::failure)
                {
                    return status::failure;
                }
                all_succeeded = all_succeeded && slot.last == status::success;
            }
            return all_succeeded ? status::success : status::running;
        }

        bool fires(std::uint32_t index, std::size_t which)
        {
            const assets::state_transition& transition = tree->states[index].transitions[which];
            switch (transition.trigger)
            {
            case assets::state_transition_trigger::success:
                return state_status(index) == status::success;
            case assets::state_transition_trigger::failure:
                return state_status(index) == status::failure;
            case assets::state_transition_trigger::condition:
                return holds(states[index].transitions[which], transition.condition);
            case assets::state_transition_trigger::event:
                return std::find(events.begin(), events.end(), transition.event) != events.end();
            case assets::state_transition_trigger::delay:
                return elapsed - states[index].entered_at >= static_cast<double>(transition.seconds);
            }
            return false;
        }

        void tick()
        {
            ++ticks;
            elapsed += static_cast<double>(delta);
            events = std::move(pending_events);
            pending_events.clear();
            for (std::size_t index = 0; index < tree->evaluators.size(); ++index)
            {
                run(evaluators[index], tree->evaluators[index]);
            }
            if (path.empty())
            {
                std::vector<std::uint32_t> chosen;
                if (select(0, chosen))
                {
                    enter_from(chosen, 0);
                }
                events.clear();
                return;
            }
            for (const std::uint32_t index : path)
            {
                const assets::state_tree_state& asset = tree->states[index];
                for (std::size_t task = 0; task < asset.tasks.size(); ++task)
                {
                    if (states[index].tasks[task].running)
                    {
                        run(states[index].tasks[task], asset.tasks[task]);
                    }
                }
            }
            // The leaf's transitions first, then each ancestor's; the first that fires and can be taken.
            const std::vector<std::uint32_t> from = path;
            for (auto it = from.rbegin(); it != from.rend(); ++it)
            {
                const std::size_t count = tree->states[*it].transitions.size();
                for (std::size_t which = 0; which < count; ++which)
                {
                    if (fires(*it, which) && transition_to(tree->states[*it].transitions[which].target))
                    {
                        events.clear();
                        return;
                    }
                }
            }
            reselect_by_utility();
            events.clear();
        }

        void stop_all()
        {
            exit_from(0);
            for (std::size_t index = 0; index < tree->evaluators.size(); ++index)
            {
                stop_slot(evaluators[index], tree->evaluators[index]);
            }
        }

        // Runs @p work with the context set and the instance busy, then a stop asked for meanwhile.
        template<typename Work>
        void guarded(node& on, const engine_services* with, float seconds, Work&& work)
        {
            busy = true;
            owner = &on;
            services = with;
            delta = seconds;
            work();
            if (stop_requested)
            {
                stop_requested = false;
                delta = 0.0f;
                stop_all();
            }
            busy = false;
        }

        // Every slot with the leaf it runs.
        template<typename Visit>
        void each_slot(Visit&& visit)
        {
            for (std::size_t index = 0; index < tree->evaluators.size(); ++index)
            {
                visit(evaluators[index], tree->evaluators[index]);
            }
            for (std::size_t index = 0; index < tree->states.size(); ++index)
            {
                const assets::state_tree_state& asset = tree->states[index];
                for (std::size_t i = 0; i < asset.tasks.size(); ++i)
                {
                    visit(states[index].tasks[i], asset.tasks[i]);
                }
                for (std::size_t i = 0; i < asset.conditions.size(); ++i)
                {
                    visit(states[index].conditions[i], asset.conditions[i]);
                }
                for (std::size_t i = 0; i < asset.transitions.size(); ++i)
                {
                    visit(states[index].transitions[i], asset.transitions[i].condition);
                }
            }
        }
    };

    state_tree_instance::state_tree_instance(std::shared_ptr<const assets::state_tree> tree)
        : m_impl{std::make_unique<impl>()}
    {
        if (!tree || tree->states.empty())
        {
            throw std::invalid_argument("a state tree needs at least one state");
        }
        impl& self = *m_impl;
        self.self = this;
        self.tree = std::move(tree);
        self.states.resize(self.tree->states.size());
        self.scores.assign(self.tree->states.size(), -1.0f);
        for (std::size_t index = 0; index < self.states.size(); ++index)
        {
            const assets::state_tree_state& asset = self.tree->states[index];
            for (const assets::state_transition& transition : asset.transitions)
            {
                if (transition.target >= self.tree->states.size())
                {
                    throw std::invalid_argument("a transition of the state '" + asset.name + "' goes to no state");
                }
            }
            self.states[index].tasks.resize(asset.tasks.size());
            self.states[index].conditions.resize(asset.conditions.size());
            self.states[index].transitions.resize(asset.transitions.size());
        }
        self.evaluators.resize(self.tree->evaluators.size());
        for (const auto& [key, value] : self.tree->blackboard)
        {
            self.board.set(key, to_blackboard_value(value));
        }
    }

    state_tree_instance::~state_tree_instance() = default;

    void state_tree_instance::tick(node& owner, const engine_services* services, float delta_seconds)
    {
        if (m_impl->busy)
        {
            return;
        }
        m_impl->guarded(owner, services, delta_seconds, [this]() { m_impl->tick(); });
    }

    void state_tree_instance::stop(node& owner, const engine_services* services)
    {
        if (m_impl->busy)
        {
            m_impl->stop_requested = true;
            return;
        }
        m_impl->guarded(owner, services, 0.0f, [this]() { m_impl->stop_all(); });
    }

    void state_tree_instance::send_event(std::string name)
    {
        m_impl->pending_events.push_back(std::move(name));
    }

    bool state_tree_instance::busy() const noexcept
    {
        return m_impl->busy;
    }

    std::size_t state_tree_instance::drop_tasks(node& owner,
                                                const engine_services* services,
                                                const std::function<bool(const void* address)>& in_image)
    {
        if (m_impl->busy || !holds_code(in_image))
        {
            return 0;
        }
        stop(owner, services);
        std::size_t dropped = 0;
        m_impl->each_slot(
            [&](leaf_slot& slot, const assets::behavior_tree_node&)
            {
                if (slot.made && task_code_in_image(*slot.made, in_image))
                {
                    slot.made.reset();
                    slot.tried = false;
                    slot.running = false;
                    ++dropped;
                }
            });
        return dropped;
    }

    bool state_tree_instance::holds_code(const std::function<bool(const void* address)>& in_image) const
    {
        bool found = false;
        m_impl->each_slot([&](const leaf_slot& slot, const assets::behavior_tree_node&)
                          { found = found || (slot.made && task_code_in_image(*slot.made, in_image)); });
        return found;
    }

    const assets::state_tree& state_tree_instance::tree() const noexcept
    {
        return *m_impl->tree;
    }

    const std::shared_ptr<const assets::state_tree>& state_tree_instance::shared_tree() const noexcept
    {
        return m_impl->tree;
    }

    blackboard& state_tree_instance::board() noexcept
    {
        return m_impl->board;
    }

    const blackboard& state_tree_instance::board() const noexcept
    {
        return m_impl->board;
    }

    std::span<const std::uint32_t> state_tree_instance::active_path() const noexcept
    {
        return m_impl->path;
    }

    std::span<const float> state_tree_instance::state_scores() const noexcept
    {
        return m_impl->scores;
    }

    std::string_view state_tree_instance::active_state() const noexcept
    {
        return m_impl->path.empty() ? std::string_view{}
                                    : std::string_view{m_impl->tree->states[m_impl->path.back()].name};
    }

    bool state_tree_instance::is_active(std::string_view name) const noexcept
    {
        return std::any_of(m_impl->path.begin(),
                           m_impl->path.end(),
                           [&](std::uint32_t index) { return m_impl->tree->states[index].name == name; });
    }

    double state_tree_instance::state_seconds() const noexcept
    {
        return m_impl->path.empty() ? 0.0 : m_impl->elapsed - m_impl->states[m_impl->path.back()].entered_at;
    }

    std::uint64_t state_tree_instance::transitions() const noexcept
    {
        return m_impl->transitions;
    }

    std::uint64_t state_tree_instance::ticks() const noexcept
    {
        return m_impl->ticks;
    }

    std::shared_ptr<const assets::state_tree> share_state_tree(assets::state_tree tree)
    {
        return std::make_shared<const assets::state_tree>(std::move(tree));
    }

    std::shared_ptr<const assets::state_tree>
    load_state_tree(std::string_view reference, const assets::asset_database* database, std::string* error)
    {
        const auto fail = [error](std::string message) -> std::shared_ptr<const assets::state_tree>
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return nullptr;
        };
        std::string path{reference};
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            const std::optional<std::string> found = database != nullptr ? database->path_of(*id) : std::nullopt;
            if (!found.has_value())
            {
                return fail(database == nullptr ? "no asset database to look up " + id->to_string() + " in"
                                                : "the asset database has no asset " + id->to_string());
            }
            path = *found;
        }
        const core::vfs& files = core::default_vfs();
        const std::filesystem::path file = core::os::utf8_path(path);
        std::string key = files.canonical_key(file);
        auto& loaded = loaded_trees();
        if (const auto it = loaded.find(key); it != loaded.end())
        {
            if (std::shared_ptr<const assets::state_tree> held = it->second.lock())
            {
                return held;
            }
        }
        std::string text;
        std::string problem;
        if (!files.read_text_file(file, text, &problem))
        {
            return fail("cannot read " + path + ": " + problem);
        }
        std::optional<assets::state_tree> tree = assets::parse_state_tree(text, path, &problem);
        if (!tree.has_value())
        {
            return fail(path + " is not a state tree: " + problem);
        }
        std::erase_if(loaded, [](const auto& entry) { return entry.second.expired(); });
        auto made = std::make_shared<const assets::state_tree>(std::move(*tree));
        loaded[std::move(key)] = made;
        return made;
    }
} // namespace runtime::ai
