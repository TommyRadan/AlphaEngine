// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ai"

#include <runtime/ai/behavior_tree.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <utility>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <assets/utility_asset.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/ai/ai_recorder.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/nav_agent_component.hpp>
#endif
#if ALPHA_WITH_SCRIPTING
#include <runtime/scripting/script_leaf.hpp>
#endif

namespace runtime::ai
{
    namespace
    {
        // The leaf's @c key argument; warns the first time, through @p warned, it has none.
        std::string key_of(task_context& context, bool& warned)
        {
            std::string key = context.arg_string("key");
            if (key.empty() && !warned)
            {
                warned = true;
                LOG_WRN("behaviour tree of '%s': the leaf '%s' has no 'key' argument",
                        context.owner.name().c_str(),
                        context.leaf.leaf.c_str());
            }
            return key;
        }

        struct set_task final : task
        {
            bool warned{false};

            status start(task_context& context) override
            {
                const std::string key = key_of(context, warned);
                const assets::behavior_tree_value* value = context.arg("value");
                if (key.empty())
                {
                    return status::failure;
                }
                context.board.set(key, value != nullptr ? to_blackboard_value(*value) : blackboard_value{});
                return status::success;
            }

            status update(task_context& context) override
            {
                return start(context);
            }
        };

        struct clear_task final : task
        {
            bool warned{false};

            status start(task_context& context) override
            {
                const std::string key = key_of(context, warned);
                if (key.empty())
                {
                    return status::failure;
                }
                context.board.erase(key);
                return status::success;
            }

            status update(task_context& context) override
            {
                return start(context);
            }
        };

        struct log_task final : task
        {
            status start(task_context& context) override
            {
                const std::string level = context.arg_string("level");
                const char* owner = context.owner.name().c_str();
                const std::string message = context.arg_string("message");
                if (level == "warning")
                {
                    LOG_WRN("behaviour tree of '%s': %s", owner, message.c_str());
                }
                else if (level == "info")
                {
                    LOG_INF("behaviour tree of '%s': %s", owner, message.c_str());
                }
                else if (level == "debug")
                {
                    LOG_DBG("behaviour tree of '%s': %s", owner, message.c_str());
                }
                else
                {
                    LOG_TRC("behaviour tree of '%s': %s", owner, message.c_str());
                }
                if (context.services != nullptr && context.services->ai_recorder != nullptr)
                {
                    context.services->ai_recorder->log(context.owner, message);
                }
                return status::success;
            }

            status update(task_context& context) override
            {
                return start(context);
            }
        };

#if ALPHA_WITH_PHYSICS
        // Walks the node's nav agent to the position the leaf's key names,
        // following a node that moves.
        struct move_to_task final : task
        {
            core::math::dvec3 heading{};
            // The agent's destination count right after this task last sent it.
            std::uint64_t sent{0};
            bool warned_key{false};
            bool warned_agent{false};

            runtime::nav_agent_component* agent_of(task_context& context)
            {
                runtime::nav_agent_component* agent = context.owner.get_component<runtime::nav_agent_component>();
                if (agent == nullptr && !warned_agent)
                {
                    warned_agent = true;
                    LOG_WRN("behaviour tree of '%s': move_to needs a nav_agent component on the node",
                            context.owner.name().c_str());
                }
                return agent;
            }

            status start(task_context& context) override
            {
                runtime::nav_agent_component* agent = agent_of(context);
                const std::optional<core::math::dvec3> goal = context.board.get_position(key_of(context, warned_key));
                if (agent == nullptr || !goal.has_value())
                {
                    return status::failure;
                }
                heading = *goal;
                agent->set_destination(heading);
                sent = agent->destination_changes();
                return status::running;
            }

            status update(task_context& context) override
            {
                runtime::nav_agent_component* agent = context.owner.get_component<runtime::nav_agent_component>();
                const std::optional<core::math::dvec3> goal = context.board.get_position(context.arg_string("key"));
                if (agent == nullptr || !goal.has_value())
                {
                    if (agent != nullptr && agent->destination_changes() == sent)
                    {
                        agent->stop();
                    }
                    return status::failure;
                }
                // A goal that moved (a node followed) is walked to again.
                if (core::math::length(*goal - heading) > 0.5)
                {
                    heading = *goal;
                    agent->set_destination(heading);
                    sent = agent->destination_changes();
                    return status::running;
                }
                return agent->arrived() ? status::success : status::running;
            }

            // Stops the agent only while it still walks where this task
            // sent it: a task that took over in the same tick (a selector
            // switching branches) has sent it on by the time this one is
            // stopped, even to the same place.
            void stop(task_context& context) override
            {
                runtime::nav_agent_component* agent = context.owner.get_component<runtime::nav_agent_component>();
                if (agent != nullptr && agent->destination_changes() == sent)
                {
                    agent->stop();
                }
            }
        };
#endif

        bool
        compare_values(const blackboard_value& held, const assets::behavior_tree_value& wanted, std::string_view op)
        {
            const bool equal_op = op == "==";
            const bool unequal_op = op == "!=";
            if (const double* number = std::get_if<double>(&held))
            {
                const double* other = std::get_if<double>(&wanted);
                if (other == nullptr)
                {
                    return unequal_op;
                }
                if (equal_op)
                {
                    return *number == *other;
                }
                if (unequal_op)
                {
                    return *number != *other;
                }
                if (op == "<")
                {
                    return *number < *other;
                }
                if (op == "<=")
                {
                    return *number <= *other;
                }
                if (op == ">")
                {
                    return *number > *other;
                }
                if (op == ">=")
                {
                    return *number >= *other;
                }
                return false;
            }
            const blackboard_value other = to_blackboard_value(wanted);
            bool same = false;
            if (std::holds_alternative<bool>(held) || std::holds_alternative<std::string>(held))
            {
                same = held == other;
            }
            else if (const core::math::vec3* vector = std::get_if<core::math::vec3>(&held))
            {
                const core::math::vec3* wanted_vector = std::get_if<core::math::vec3>(&other);
                same = wanted_vector != nullptr && vector->x == wanted_vector->x && vector->y == wanted_vector->y &&
                       vector->z == wanted_vector->z;
            }
            return equal_op ? same : (unequal_op ? !same : false);
        }

        // A condition leaf run as a task that answers at once.
        struct condition_task final : task
        {
            condition_function check;

            explicit condition_task(condition_function function) : check{std::move(function)} {}

            status start(task_context& context) override
            {
                return check(context) ? status::success : status::failure;
            }

            status update(task_context& context) override
            {
                return start(context);
            }
        };

        // Hands @p visit the code of @p function: the type of its callable,
        // and a plain function's address.
        template<typename Signature>
        void visit_function(const std::function<Signature>& function,
                            std::string_view holder,
                            const std::function<void(const void* code, std::string_view holder)>& visit)
        {
            if (!function)
            {
                return;
            }
            visit(&function.target_type(), holder);
            if (const auto* plain = function.template target<Signature*>())
            {
                visit(reinterpret_cast<const void*>(*plain), holder); // NOLINT(*-reinterpret-cast)
            }
        }

        template<typename Signature>
        bool function_in_image(const std::function<Signature>& function,
                               const std::function<bool(const void* address)>& in_image)
        {
            bool found = false;
            visit_function(function,
                           {},
                           [&found, &in_image](const void* code, std::string_view)
                           { found = found || in_image(code); });
            return found;
        }

        // The behaviour trees loaded, by canonical key, while held.
        std::map<std::string, std::weak_ptr<const assets::behavior_tree>, std::less<>>& loaded_trees()
        {
            static std::map<std::string, std::weak_ptr<const assets::behavior_tree>, std::less<>> trees;
            return trees;
        }
    } // namespace

    std::string_view status_name(status value) noexcept
    {
        switch (value)
        {
        case status::idle:
            return "idle";
        case status::running:
            return "running";
        case status::success:
            return "success";
        case status::failure:
            return "failure";
        }
        return {};
    }

    const assets::behavior_tree_value* task_context::arg(std::string_view name) const
    {
        const auto it = leaf.args.find(name);
        return it != leaf.args.end() ? &it->second : nullptr;
    }

    std::string task_context::arg_string(std::string_view name, std::string_view fallback) const
    {
        const assets::behavior_tree_value* value = arg(name);
        const std::string* text = value != nullptr ? std::get_if<std::string>(value) : nullptr;
        return text != nullptr ? *text : std::string{fallback};
    }

    double task_context::arg_number(std::string_view name, double fallback) const
    {
        const assets::behavior_tree_value* value = arg(name);
        const double* number = value != nullptr ? std::get_if<double>(value) : nullptr;
        return number != nullptr ? *number : fallback;
    }

    task::~task() = default;

    status task::start(task_context&)
    {
        return status::running;
    }

    void task::stop(task_context&) {}

    struct leaf_registry::impl
    {
        std::map<std::string, task_factory, std::less<>> tasks;
        std::map<std::string, condition_function, std::less<>> conditions;
        std::map<std::string, utility_input_function, std::less<>> inputs;
        std::uint64_t generation{0};
    };

    leaf_registry::leaf_registry() : m_impl{std::make_unique<impl>()}
    {
        std::map<std::string, task_factory, std::less<>>& tasks = m_impl->tasks;
        tasks["set"] = [](const assets::behavior_tree_node&) { return std::make_unique<set_task>(); };
        tasks["clear"] = [](const assets::behavior_tree_node&) { return std::make_unique<clear_task>(); };
        tasks["log"] = [](const assets::behavior_tree_node&) { return std::make_unique<log_task>(); };
        tasks["run_query"] = [](const assets::behavior_tree_node&) { return make_run_query_task(); };
        tasks["use_smart_object"] = [](const assets::behavior_tree_node&) { return make_use_smart_object_task(); };
#if ALPHA_WITH_PHYSICS
        tasks["move_to"] = [](const assets::behavior_tree_node&) { return std::make_unique<move_to_task>(); };
#endif
        std::map<std::string, condition_function, std::less<>>& conditions = m_impl->conditions;
        conditions["is_set"] = [](task_context& context) { return context.board.has(context.arg_string("key")); };
        conditions["compare"] = [](task_context& context)
        {
            const blackboard_value* held = context.board.find(context.arg_string("key"));
            const assets::behavior_tree_value* wanted = context.arg("value");
            if (held == nullptr || wanted == nullptr)
            {
                return false;
            }
            return compare_values(*held, *wanted, context.arg_string("op", "=="));
        };
    }

    leaf_registry::~leaf_registry() = default;

    leaf_registry& leaf_registry::instance()
    {
        static leaf_registry registry;
        return registry;
    }

    void leaf_registry::add_task(std::string name, task_factory factory)
    {
        m_impl->tasks[std::move(name)] = std::move(factory);
        ++m_impl->generation;
    }

    bool leaf_registry::remove_task(std::string_view name)
    {
        const auto it = m_impl->tasks.find(name);
        if (it == m_impl->tasks.end())
        {
            return false;
        }
        m_impl->tasks.erase(it);
        ++m_impl->generation;
        return true;
    }

    void leaf_registry::add_condition(std::string name, condition_function check)
    {
        m_impl->conditions[std::move(name)] = std::move(check);
        ++m_impl->generation;
    }

    bool leaf_registry::remove_condition(std::string_view name)
    {
        const auto it = m_impl->conditions.find(name);
        if (it == m_impl->conditions.end())
        {
            return false;
        }
        m_impl->conditions.erase(it);
        ++m_impl->generation;
        return true;
    }

    bool leaf_registry::has_task(std::string_view name) const
    {
        return m_impl->tasks.contains(name);
    }

    bool leaf_registry::has_condition(std::string_view name) const
    {
        return m_impl->conditions.contains(name);
    }

    std::vector<std::string> leaf_registry::task_names() const
    {
        std::vector<std::string> names;
        names.reserve(m_impl->tasks.size());
        for (const auto& [name, factory] : m_impl->tasks)
        {
            names.push_back(name);
        }
        return names;
    }

    std::vector<std::string> leaf_registry::condition_names() const
    {
        std::vector<std::string> names;
        names.reserve(m_impl->conditions.size());
        for (const auto& [name, check] : m_impl->conditions)
        {
            names.push_back(name);
        }
        return names;
    }

    void leaf_registry::add_input(std::string name, utility_input_function function)
    {
        m_impl->inputs[std::move(name)] = std::move(function);
        ++m_impl->generation;
    }

    bool leaf_registry::remove_input(std::string_view name)
    {
        const auto it = m_impl->inputs.find(name);
        if (it == m_impl->inputs.end())
        {
            return false;
        }
        m_impl->inputs.erase(it);
        ++m_impl->generation;
        return true;
    }

    bool leaf_registry::has_input(std::string_view name) const
    {
        return m_impl->inputs.contains(name);
    }

    const utility_input_function* leaf_registry::find_input(std::string_view name) const
    {
        const auto it = m_impl->inputs.find(name);
        return it != m_impl->inputs.end() ? &it->second : nullptr;
    }

    std::unique_ptr<task> leaf_registry::make(const assets::behavior_tree_node& leaf) const
    {
        if (leaf.type == assets::behavior_node_type::condition)
        {
            const auto it = m_impl->conditions.find(leaf.leaf);
            return it != m_impl->conditions.end() && it->second ? std::make_unique<condition_task>(it->second)
                                                                : nullptr;
        }
        const auto it = m_impl->tasks.find(leaf.leaf);
        return it != m_impl->tasks.end() && it->second ? it->second(leaf) : nullptr;
    }

    std::size_t leaf_registry::forget(const std::function<bool(const void* address)>& in_image)
    {
        if (!in_image)
        {
            return 0;
        }
        const std::size_t tasks =
            std::erase_if(m_impl->tasks, [&](const auto& entry) { return function_in_image(entry.second, in_image); });
        const std::size_t conditions = std::erase_if(
            m_impl->conditions, [&](const auto& entry) { return function_in_image(entry.second, in_image); });
        const std::size_t inputs =
            std::erase_if(m_impl->inputs, [&](const auto& entry) { return function_in_image(entry.second, in_image); });
        if (tasks + conditions + inputs > 0)
        {
            ++m_impl->generation;
        }
        return tasks + conditions + inputs;
    }

    std::uint64_t leaf_registry::generation() const noexcept
    {
        return m_impl->generation;
    }

    void leaf_registry::visit_code(const std::function<void(const void* code, std::string_view holder)>& visit) const
    {
        if (!visit)
        {
            return;
        }
        for (const auto& [name, factory] : m_impl->tasks)
        {
            visit_function(factory, "behaviour tree task '" + name + "'", visit);
        }
        for (const auto& [name, check] : m_impl->conditions)
        {
            visit_function(check, "behaviour tree condition '" + name + "'", visit);
        }
        for (const auto& [name, function] : m_impl->inputs)
        {
            visit_function(function, "utility input '" + name + "'", visit);
        }
    }

    void register_task(std::string name, task_factory factory)
    {
        leaf_registry::instance().add_task(std::move(name), std::move(factory));
    }

    bool unregister_task(std::string_view name)
    {
        return leaf_registry::instance().remove_task(name);
    }

    void register_condition(std::string name, condition_function check)
    {
        leaf_registry::instance().add_condition(std::move(name), std::move(check));
    }

    bool unregister_condition(std::string_view name)
    {
        return leaf_registry::instance().remove_condition(name);
    }

    bool has_task(std::string_view name)
    {
        return leaf_registry::instance().has_task(name);
    }

    bool has_condition(std::string_view name)
    {
        return leaf_registry::instance().has_condition(name);
    }

    std::vector<std::string> task_names()
    {
        return leaf_registry::instance().task_names();
    }

    std::vector<std::string> condition_names()
    {
        return leaf_registry::instance().condition_names();
    }

    bool task_code_in_image(const task& made, const std::function<bool(const void* address)>& in_image)
    {
        if (!in_image)
        {
            return false;
        }
        if (const auto* condition = dynamic_cast<const condition_task*>(&made))
        {
            return function_in_image(condition->check, in_image);
        }
        return in_image(&typeid(made));
    }

    struct tree_instance::impl
    {
        // The run-time state of one node.
        struct node_runtime
        {
            node_state state;
            // A sequence's running child.
            std::size_t cursor{0};
            // A repeat's finished runs.
            int count{0};
            // When a wait or a timeout started, in elapsed seconds; negative while not started.
            double started_at{-1.0};
            // When a cooldown lets its child run again.
            double ready_at{0.0};
            // A parallel's finished children's answers.
            std::vector<status> finished;
            // A utility selector's choice, and its children's scores.
            utility_selection selection;
            std::vector<float> scores;
            // A leaf's task, made the first time it runs.
            std::unique_ptr<task> leaf_task;
            bool leaf_made{false};
            // The registry's generation a leaf found nothing registered at.
            std::uint64_t leaf_generation{0};
            bool leaf_started{false};
        };

        std::shared_ptr<const assets::behavior_tree> tree;
        std::vector<node_runtime> nodes;
        std::vector<node_state> states;
        blackboard board;
        std::uint64_t ticks{0};
        double elapsed{0.0};
        status last{status::idle};
        // A tick or a halt is running.
        bool busy{false};
        // A halt was asked for while busy, done as the tick ends.
        bool halt_requested{false};

        // What the tick or halt in progress runs for.
        node* owner{nullptr};
        const engine_services* services{nullptr};
        float delta{0.0f};
        tree_instance* self{nullptr};

        task_context context_for(std::uint32_t index)
        {
            return task_context{*owner, board, tree->nodes[index], services, delta, self};
        }

        void make_leaf(std::uint32_t index)
        {
            node_runtime& runtime = nodes[index];
            runtime.leaf_made = true;
            const assets::behavior_tree_node& leaf = tree->nodes[index];
            const bool condition = leaf.type == assets::behavior_node_type::condition;
            if (!leaf.script.empty())
            {
#if ALPHA_WITH_SCRIPTING
                std::string error;
                runtime.leaf_task = scripting::make_script_leaf(services, leaf, condition, error);
                if (!runtime.leaf_task)
                {
                    LOG_ERR("behaviour tree of '%s': the script %s '%s' does not run: %s",
                            owner->name().c_str(),
                            condition ? "condition" : "task",
                            leaf.script.c_str(),
                            error.c_str());
                }
#else
                LOG_ERR("behaviour tree of '%s': the script leaf '%s' needs the engine's scripting",
                        owner->name().c_str(),
                        leaf.script.c_str());
#endif
                return;
            }
            runtime.leaf_task = leaf_registry::instance().make(leaf);
            runtime.leaf_generation = leaf_registry::instance().generation();
            if (!runtime.leaf_task)
            {
                LOG_ERR("behaviour tree of '%s': no %s is registered as '%s'",
                        owner->name().c_str(),
                        condition ? "condition" : "task",
                        leaf.leaf.c_str());
            }
        }

        // Stops @p index and every running node under it.
        void halt(std::uint32_t index)
        {
            node_runtime& runtime = nodes[index];
            if (runtime.leaf_started && runtime.leaf_task)
            {
                task_context context = context_for(index);
                runtime.leaf_task->stop(context);
            }
            runtime.leaf_started = false;
            runtime.cursor = 0;
            runtime.count = 0;
            runtime.started_at = -1.0;
            runtime.finished.clear();
            runtime.selection.reset();
            runtime.state.running = false;
            for (const std::uint32_t child : tree->nodes[index].children)
            {
                if (nodes[child].state.running || nodes[child].leaf_started)
                {
                    halt(child);
                }
            }
        }

        status run_leaf(std::uint32_t index)
        {
            node_runtime& runtime = nodes[index];
            // A name nothing was registered under is looked up again once
            // the registry changed (a module library loaded).
            if (!runtime.leaf_made || (!runtime.leaf_task && tree->nodes[index].script.empty() &&
                                       runtime.leaf_generation != leaf_registry::instance().generation()))
            {
                make_leaf(index);
            }
            if (!runtime.leaf_task)
            {
                return status::failure;
            }
            task_context context = context_for(index);
            if (!runtime.leaf_started)
            {
                const status answer = runtime.leaf_task->start(context);
                runtime.leaf_started = answer == status::running;
                return answer;
            }
            const status answer = runtime.leaf_task->update(context);
            runtime.leaf_started = answer == status::running;
            return answer;
        }

        // Scores a utility selector's children, then runs the one it chooses (see the file notes).
        status run_utility_selector(std::uint32_t index)
        {
            const assets::behavior_tree_node& node = tree->nodes[index];
            node_runtime& runtime = nodes[index];
            const utility_context context{*owner, board, services};
            runtime.scores.resize(node.children.size());
            for (std::size_t c = 0; c < node.children.size(); ++c)
            {
                runtime.scores[c] = score_option(tree->nodes[node.children[c]].utility, context);
                nodes[node.children[c]].state.score = runtime.scores[c];
            }
            const std::size_t before = runtime.selection.chosen();
            const std::size_t chosen = runtime.selection.choose(runtime.scores, node.hysteresis, node.seconds, elapsed);
            for (std::size_t c = 0; c < node.children.size(); ++c)
            {
                const std::uint32_t child = node.children[c];
                if (c != chosen && (nodes[child].state.running || nodes[child].leaf_started))
                {
                    halt(child);
                }
            }
            if (chosen == utility_selection::none)
            {
                return status::failure;
            }
            if (before != chosen)
            {
                LOG_TRC("behaviour tree of '%s': the utility selector %u chose child %zu (%.3f)",
                        owner->name().c_str(),
                        index,
                        chosen + 1,
                        static_cast<double>(runtime.scores[chosen]));
            }
            const status answer = run(node.children[chosen]);
            if (answer != status::running)
            {
                runtime.selection.reset();
            }
            return answer;
        }

        status run(std::uint32_t index)
        {
            const status answer = evaluate(index);
            node_state& state = nodes[index].state;
            state.last = answer;
            state.running = answer == status::running;
            state.last_tick = ticks;
            return answer;
        }

        status evaluate(std::uint32_t index)
        {
            const assets::behavior_tree_node& node = tree->nodes[index];
            node_runtime& runtime = nodes[index];
            const std::vector<std::uint32_t>& children = node.children;
            using type = assets::behavior_node_type;
            switch (node.type)
            {
            case type::sequence:
                for (std::size_t c = runtime.cursor; c < children.size(); ++c)
                {
                    const status answer = run(children[c]);
                    if (answer == status::running)
                    {
                        runtime.cursor = c;
                        return status::running;
                    }
                    if (answer == status::failure)
                    {
                        runtime.cursor = 0;
                        return status::failure;
                    }
                }
                runtime.cursor = 0;
                return status::success;
            case type::reactive_sequence:
                for (const std::uint32_t child : children)
                {
                    const status answer = run(child);
                    if (answer != status::success)
                    {
                        return answer;
                    }
                }
                return status::success;
            case type::selector:
                for (const std::uint32_t child : children)
                {
                    const status answer = run(child);
                    if (answer != status::failure)
                    {
                        return answer;
                    }
                }
                return status::failure;
            case type::parallel:
            {
                runtime.finished.resize(children.size(), status::idle);
                std::size_t successes = 0;
                std::size_t failures = 0;
                for (std::size_t c = 0; c < children.size(); ++c)
                {
                    if (runtime.finished[c] == status::idle)
                    {
                        const status answer = run(children[c]);
                        if (answer != status::running)
                        {
                            runtime.finished[c] = answer;
                        }
                    }
                    successes += runtime.finished[c] == status::success ? 1 : 0;
                    failures += runtime.finished[c] == status::failure ? 1 : 0;
                }
                std::optional<status> outcome;
                if (node.parallel_all)
                {
                    outcome = failures > 0
                                  ? std::optional{status::failure}
                                  : (successes == children.size() ? std::optional{status::success} : std::nullopt);
                }
                else
                {
                    outcome = successes > 0
                                  ? std::optional{status::success}
                                  : (failures == children.size() ? std::optional{status::failure} : std::nullopt);
                }
                if (!outcome.has_value())
                {
                    return status::running;
                }
                for (const std::uint32_t child : children)
                {
                    if (nodes[child].state.running)
                    {
                        halt(child);
                    }
                }
                runtime.finished.clear();
                return *outcome;
            }
            case type::utility_selector:
                return run_utility_selector(index);
            case type::inverter:
            {
                const status answer = run(children.front());
                return answer == status::success   ? status::failure
                       : answer == status::failure ? status::success
                                                   : answer;
            }
            case type::succeeder:
            {
                const status answer = run(children.front());
                return answer == status::failure ? status::success : answer;
            }
            case type::repeat:
            {
                const status answer = run(children.front());
                if (answer == status::running)
                {
                    return status::running;
                }
                if (answer == status::failure)
                {
                    runtime.count = 0;
                    return status::failure;
                }
                ++runtime.count;
                if (node.count > 0 && runtime.count >= node.count)
                {
                    runtime.count = 0;
                    return status::success;
                }
                return status::running;
            }
            case type::cooldown:
            {
                if (elapsed < runtime.ready_at)
                {
                    return status::failure;
                }
                const status answer = run(children.front());
                if (answer != status::running)
                {
                    runtime.ready_at = elapsed + node.seconds;
                }
                return answer;
            }
            case type::timeout:
            {
                if (runtime.started_at < 0.0)
                {
                    runtime.started_at = elapsed;
                }
                if (elapsed - runtime.started_at >= node.seconds)
                {
                    runtime.started_at = -1.0;
                    if (nodes[children.front()].state.running)
                    {
                        halt(children.front());
                    }
                    return status::failure;
                }
                const status answer = run(children.front());
                if (answer != status::running)
                {
                    runtime.started_at = -1.0;
                }
                return answer;
            }
            case type::wait:
                if (runtime.started_at < 0.0)
                {
                    runtime.started_at = elapsed;
                }
                if (elapsed - runtime.started_at >= node.seconds)
                {
                    runtime.started_at = -1.0;
                    return status::success;
                }
                return status::running;
            case type::task:
            case type::condition:
                return run_leaf(index);
            }
            return status::failure;
        }
    };

    namespace
    {
        // Why @p tree cannot run (see the constructor's notes), or empty when it can.
        std::string tree_problem(const assets::behavior_tree& tree)
        {
            if (tree.nodes.empty())
            {
                return "the tree has no nodes";
            }
            std::vector<bool> has_parent(tree.nodes.size(), false);
            for (std::size_t index = 0; index < tree.nodes.size(); ++index)
            {
                const assets::behavior_tree_node& node = tree.nodes[index];
                const std::string where = "node " + std::to_string(index);
                for (const std::uint32_t child : node.children)
                {
                    if (child <= index || child >= tree.nodes.size())
                    {
                        return where + " names child " + std::to_string(child) +
                               ", which does not come after it in the tree";
                    }
                    if (has_parent[child])
                    {
                        return "node " + std::to_string(child) + " has more than one parent";
                    }
                    has_parent[child] = true;
                }
                if (assets::is_decorator(node.type) && node.children.size() != 1)
                {
                    return where + " is a decorator with " + std::to_string(node.children.size()) +
                           " children, not one";
                }
                if (!assets::is_composite(node.type) && !assets::is_decorator(node.type) && !node.children.empty())
                {
                    return where + " is a leaf with children";
                }
            }
            return {};
        }
    } // namespace

    tree_instance::tree_instance(std::shared_ptr<const assets::behavior_tree> tree) : m_impl{std::make_unique<impl>()}
    {
        if (!tree)
        {
            throw std::invalid_argument{"runtime::ai::tree_instance: no tree"};
        }
        if (const std::string problem = tree_problem(*tree); !problem.empty())
        {
            throw std::invalid_argument{"runtime::ai::tree_instance: " + problem};
        }
        m_impl->tree = std::move(tree);
        m_impl->nodes.resize(m_impl->tree->nodes.size());
        m_impl->states.resize(m_impl->tree->nodes.size());
        m_impl->self = this;
        for (const auto& [key, value] : m_impl->tree->blackboard)
        {
            m_impl->board.set(key, to_blackboard_value(value));
        }
    }

    tree_instance::~tree_instance() = default;

    status tree_instance::tick(node& owner, const engine_services* services, float delta_seconds)
    {
        impl& self = *m_impl;
        if (self.busy)
        {
            return self.last;
        }
        self.busy = true;
        self.owner = &owner;
        self.services = services;
        self.delta = delta_seconds;
        ++self.ticks;
        self.elapsed += static_cast<double>(delta_seconds);
        self.last = self.run(0);
        // A node that ran on an earlier tick and was not reached on this one
        // is stopped, its parents (earlier in the list) before it.
        for (std::uint32_t index = 0; index < self.nodes.size(); ++index)
        {
            impl::node_runtime& runtime = self.nodes[index];
            if (runtime.state.running && runtime.state.last_tick != self.ticks)
            {
                self.halt(index);
            }
        }
        // A halt a leaf asked for while the tree ran.
        if (self.halt_requested)
        {
            self.halt_requested = false;
            self.halt(0);
        }
        self.halt_requested = false;
        for (std::size_t index = 0; index < self.nodes.size(); ++index)
        {
            self.states[index] = self.nodes[index].state;
        }
        self.busy = false;
        return self.last;
    }

    void tree_instance::halt(node& owner, const engine_services* services)
    {
        impl& self = *m_impl;
        if (self.busy)
        {
            self.halt_requested = true;
            return;
        }
        self.busy = true;
        self.owner = &owner;
        self.services = services;
        self.delta = 0.0f;
        self.halt(0);
        // One asked for while halting: everything is stopped already.
        self.halt_requested = false;
        for (std::size_t index = 0; index < self.nodes.size(); ++index)
        {
            self.states[index] = self.nodes[index].state;
        }
        self.busy = false;
    }

    bool tree_instance::busy() const noexcept
    {
        return m_impl->busy;
    }

    bool tree_instance::holds_code(const std::function<bool(const void* address)>& in_image) const
    {
        return std::any_of(m_impl->nodes.begin(),
                           m_impl->nodes.end(),
                           [&in_image](const impl::node_runtime& runtime)
                           { return runtime.leaf_task && task_code_in_image(*runtime.leaf_task, in_image); });
    }

    std::size_t tree_instance::drop_tasks(node& owner,
                                          const engine_services* services,
                                          const std::function<bool(const void* address)>& in_image)
    {
        impl& self = *m_impl;
        if (self.busy || !holds_code(in_image))
        {
            return 0;
        }
        halt(owner, services);
        std::size_t dropped = 0;
        for (impl::node_runtime& runtime : self.nodes)
        {
            if (runtime.leaf_task && task_code_in_image(*runtime.leaf_task, in_image))
            {
                runtime.leaf_task.reset();
                runtime.leaf_made = false;
                ++dropped;
            }
        }
        return dropped;
    }

    const assets::behavior_tree& tree_instance::tree() const noexcept
    {
        return *m_impl->tree;
    }

    const std::shared_ptr<const assets::behavior_tree>& tree_instance::shared_tree() const noexcept
    {
        return m_impl->tree;
    }

    blackboard& tree_instance::board() noexcept
    {
        return m_impl->board;
    }

    const blackboard& tree_instance::board() const noexcept
    {
        return m_impl->board;
    }

    std::span<const node_state> tree_instance::node_states() const noexcept
    {
        return m_impl->states;
    }

    std::vector<std::uint32_t> tree_instance::active_path() const
    {
        std::vector<std::uint32_t> path;
        const impl& self = *m_impl;
        if (!self.states[0].running)
        {
            return path;
        }
        std::uint32_t index = 0;
        for (;;)
        {
            path.push_back(index);
            const std::vector<std::uint32_t>& children = self.tree->nodes[index].children;
            const auto running = std::find_if(
                children.begin(), children.end(), [&](std::uint32_t child) { return self.states[child].running; });
            if (running == children.end())
            {
                return path;
            }
            index = *running;
        }
    }

    status tree_instance::last_status() const noexcept
    {
        return m_impl->last;
    }

    std::uint64_t tree_instance::ticks() const noexcept
    {
        return m_impl->ticks;
    }

    double tree_instance::elapsed_seconds() const noexcept
    {
        return m_impl->elapsed;
    }

    std::shared_ptr<const assets::behavior_tree> share_tree(assets::behavior_tree tree)
    {
        return std::make_shared<const assets::behavior_tree>(std::move(tree));
    }

    std::shared_ptr<const assets::behavior_tree>
    load_behavior_tree(std::string_view reference, const assets::asset_database* database, std::string* error)
    {
        const auto fail = [error](std::string message) -> std::shared_ptr<const assets::behavior_tree>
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
            if (std::shared_ptr<const assets::behavior_tree> held = it->second.lock())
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
        std::optional<assets::behavior_tree> tree = assets::is_utility_asset_path(path)
                                                        ? assets::parse_utility_asset(text, path, &problem)
                                                        : assets::parse_behavior_tree(text, path, &problem);
        if (!tree.has_value())
        {
            return fail(path + " is not a behaviour tree: " + problem);
        }
        std::erase_if(loaded, [](const auto& entry) { return entry.second.expired(); });
        auto made = std::make_shared<const assets::behavior_tree>(std::move(*tree));
        loaded[std::move(key)] = made;
        return made;
    }
} // namespace runtime::ai
