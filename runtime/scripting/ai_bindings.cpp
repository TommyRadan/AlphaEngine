// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ai_bindings.cpp
 * @brief The @c blackboard handle a script reads and writes a behaviour
 *        tree's blackboard through, and the behaviour tree leaves written
 *        in Lua (runtime/scripting/script_leaf.hpp), and, with the
 *        engine's physics, the @c perception table (noises and the seers'
 *        debug drawing), and the @c ai table (environment queries). The
 *        @c behavior_tree and @c perception
 *        components' methods are with the other components'
 *        (component_bindings.cpp).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>
#include <runtime/scripting/script_leaf.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <alpha/config.hpp>
#include <assets/utility_json.hpp>
#include <core/log.hpp>
#include <core/math/vec3.hpp>
#include <nlohmann/json.hpp>
#include <runtime/ai/ai_recorder.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/ai/utility.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/smart_object_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/engine_services.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/ai/perception.hpp>
#endif
#include <runtime/node.hpp>

namespace
{
    using runtime::scripting::raise;

    // What a hook answered, as a status; @p fallback for nil. A condition
    // (@p condition) answers success or failure only.
    runtime::ai::status status_of(const sol::object& answer, runtime::ai::status fallback, bool condition, bool& valid)
    {
        valid = true;
        if (!answer.valid() || answer.get_type() == sol::type::lua_nil || answer.get_type() == sol::type::none)
        {
            return fallback;
        }
        if (answer.get_type() == sol::type::boolean)
        {
            return answer.as<bool>() ? runtime::ai::status::success : runtime::ai::status::failure;
        }
        if (answer.get_type() == sol::type::string)
        {
            const std::string text = answer.as<std::string>();
            if (text == "running" && !condition)
            {
                return runtime::ai::status::running;
            }
            if (text == "success")
            {
                return runtime::ai::status::success;
            }
            if (text == "failure")
            {
                return runtime::ai::status::failure;
            }
        }
        valid = false;
        return runtime::ai::status::failure;
    }

    // Pushes the @c ctx table a leaf's hooks receive for @p task: its node,
    // its blackboard and the leaf's arguments.
    void push_context(lua_State* state, runtime::ai::task_context& task)
    {
        const sol::state_view lua{state};
        lua_createtable(state, 0, 3);
        sol::stack::push(state, runtime::scripting::make_node_ref(task.owner));
        lua_setfield(state, -2, "node");
        sol::stack::push(state, runtime::scripting::blackboard_ref{task.board.weak_self()});
        lua_setfield(state, -2, "blackboard");
        lua_createtable(state, 0, static_cast<int>(task.leaf.args.size()));
        for (const auto& [name, value] : task.leaf.args)
        {
            runtime::scripting::blackboard_value_to_lua(lua, runtime::ai::to_blackboard_value(value)).push(state);
            lua_setfield(state, -2, name.c_str());
        }
        lua_setfield(state, -2, "args");
    }

    // Called as leaf_hook(self, hook, ctx, task[, dt]) inside the protected
    // call, so that a failing lookup, or building ctx, is caught too: answers
    // false when self has no hook of that name; else, with ctx built from
    // the task (a light user data pointing at the task_context) when it is
    // nil, calls self[hook](self[, dt], ctx) and answers true, the hook's
    // first result and ctx.
    int leaf_hook(lua_State* state)
    {
        const bool timed = lua_gettop(state) >= 5;
        lua_pushvalue(state, 2);
        lua_gettable(state, 1);
        if (lua_isnil(state, -1))
        {
            lua_pushboolean(state, 0);
            return 1;
        }
        if (lua_isfunction(state, -1) == 0)
        {
            return luaL_error(state, "'%s' is a %s, not a function", lua_tostring(state, 2), luaL_typename(state, -1));
        }
        if (lua_isnil(state, 3))
        {
            push_context(state, *static_cast<runtime::ai::task_context*>(lua_touserdata(state, 4)));
            lua_replace(state, 3);
        }
        lua_pushvalue(state, 1);
        int arguments = 1;
        if (timed)
        {
            lua_pushvalue(state, 5);
            ++arguments;
        }
        lua_pushvalue(state, 3);
        ++arguments;
        lua_call(state, arguments, 1);
        lua_pushboolean(state, 1);
        lua_insert(state, -2);
        lua_pushvalue(state, 3);
        return 3;
    }

    // A task or condition leaf whose hooks a Lua script implements, listed
    // with its script's users (re-bound on reload, detached on shutdown).
    struct script_leaf final : runtime::ai::task, runtime::scripting::script_user
    {
        runtime::script_host::state* host{nullptr};
        runtime::scripting::script_class* script{nullptr};
        bool condition{false};
        // Invalid until the script has loaded.
        sol::table self;
        // The ctx table, made at the first call.
        sol::object context;
        // leaf_hook, as a Lua function.
        sol::object caller;
        // A hook raised an error or answered something else than a status:
        // the leaf fails until the script reloads, as a behaviour stops.
        bool failed{false};

        script_leaf(runtime::script_host::state& state, runtime::scripting::script_class& loaded, bool is_condition)
            : host{&state}, script{&loaded}, condition{is_condition}
        {
            lua_State* raw = host->lua.lua_state();
            lua_pushcfunction(raw, &leaf_hook);
            caller = sol::object{raw, -1};
            lua_pop(raw, 1);
            if (script->loaded)
            {
                self = host->make_self(*script);
            }
            script->users.push_back(this);
        }

        ~script_leaf() override
        {
            // What the leaf pressed through input.simulate goes with it.
            if (host != nullptr && host->input_simulator != nullptr)
            {
                host->input_simulator->release(reinterpret_cast<core::input_simulator::owner_id>(this));
            }
            if (script != nullptr)
            {
                std::erase(script->users, static_cast<runtime::scripting::script_user*>(this));
            }
        }

        script_leaf(const script_leaf&) = delete;
        script_leaf& operator=(const script_leaf&) = delete;
        script_leaf(script_leaf&&) = delete;
        script_leaf& operator=(script_leaf&&) = delete;

        void rebind(const std::vector<runtime::scripting::script_property>& previous) override
        {
            failed = false;
            if (!self.valid())
            {
                self = host->make_self(*script);
                return;
            }
            host->refresh_properties(self, *script, previous);
        }

        void detach() override
        {
            self = sol::table{};
            context = sol::object{};
            caller = sol::object{};
            script = nullptr;
            host = nullptr;
        }

        // Stops the leaf, as an error does: it fails from then on, and lets go of what it pressed through
        // input.simulate, since nothing of it runs to let go later.
        void fail()
        {
            failed = true;
            if (host != nullptr && host->input_simulator != nullptr)
            {
                host->input_simulator->release(reinterpret_cast<core::input_simulator::owner_id>(this));
            }
        }

        // Whether its hooks can run: the host is up, the script loaded and
        // no error stopped it.
        bool usable() const
        {
            return !failed && host != nullptr && self.valid();
        }

        // Calls @p hook, when the script defines it, with self, then
        // @p delta_seconds when non-null, then ctx; false when it raised an
        // error (logged). @p defined says whether it is defined.
        bool call(runtime::ai::task_context& task,
                  const char* hook,
                  const double* delta_seconds,
                  sol::object& answer,
                  bool& defined)
        {
            sol::state& lua = host->lua;
            lua_State* raw = lua.lua_state();
            lua_pushlightuserdata(raw, &task);
            const sol::object frame{raw, -1};
            lua_pop(raw, 1);
            const sol::object nil = sol::make_object(lua, sol::lua_nil);
            const std::array<sol::object, 5> args{self,
                                                  sol::make_object(lua, hook),
                                                  context.valid() ? context : nil,
                                                  frame,
                                                  delta_seconds != nullptr ? sol::make_object(lua, *delta_seconds)
                                                                           : nil};
            std::array<sol::object, 3> results;
            std::string error;
            const std::size_t passed = delta_seconds != nullptr ? 5 : 4;
            const void* previous_caller = host->caller;
            host->caller = this;
            const bool called =
                host->call_function(caller, std::span<const sol::object>{args.data(), passed}, error, results);
            host->caller = previous_caller;
            if (!called)
            {
                LOG_ERR("behaviour tree of '%s': %s of '%s' failed: %s",
                        task.owner.name().c_str(),
                        hook,
                        script->path.c_str(),
                        error.c_str());
                fail();
                defined = false;
                answer = nil;
                return false;
            }
            defined = results[0].get_type() == sol::type::boolean && results[0].as<bool>();
            answer = defined ? results[1] : nil;
            if (defined && !context.valid() && results[2].get_type() == sol::type::table)
            {
                context = results[2];
            }
            return true;
        }

        runtime::ai::status answer_of(runtime::ai::task_context& task,
                                      const char* hook,
                                      const sol::object& answer,
                                      runtime::ai::status fallback)
        {
            bool valid = true;
            const runtime::ai::status result = status_of(answer, fallback, condition, valid);
            if (!valid)
            {
                LOG_ERR("behaviour tree of '%s': %s of '%s' answered %s",
                        task.owner.name().c_str(),
                        hook,
                        script->path.c_str(),
                        condition ? "neither a boolean, \"success\" nor \"failure\""
                                  : "neither \"running\", \"success\", \"failure\" nor a boolean");
                fail();
            }
            return result;
        }

        runtime::ai::status start(runtime::ai::task_context& task) override
        {
            if (!usable())
            {
                return runtime::ai::status::failure;
            }
            sol::object answer;
            bool defined = false;
            if (condition)
            {
                if (!call(task, "check", nullptr, answer, defined))
                {
                    return runtime::ai::status::failure;
                }
                if (!defined)
                {
                    LOG_ERR("behaviour tree of '%s': the condition '%s' has no check",
                            task.owner.name().c_str(),
                            script->path.c_str());
                    fail();
                    return runtime::ai::status::failure;
                }
                return answer_of(task, "check", answer, runtime::ai::status::failure);
            }
            if (!call(task, "start", nullptr, answer, defined))
            {
                return runtime::ai::status::failure;
            }
            if (!defined)
            {
                // Without start, the task runs from its first update.
                return update(task);
            }
            return answer_of(task, "start", answer, runtime::ai::status::running);
        }

        runtime::ai::status update(runtime::ai::task_context& task) override
        {
            if (!usable())
            {
                return runtime::ai::status::failure;
            }
            if (condition)
            {
                return start(task);
            }
            sol::object answer;
            bool defined = false;
            const double delta = static_cast<double>(task.delta_seconds);
            if (!call(task, "update", &delta, answer, defined))
            {
                return runtime::ai::status::failure;
            }
            if (!defined)
            {
                return runtime::ai::status::success;
            }
            return answer_of(task, "update", answer, runtime::ai::status::running);
        }

        void stop(runtime::ai::task_context& task) override
        {
            if (!usable() || condition)
            {
                return;
            }
            sol::object answer;
            bool defined = false;
            call(task, "stop", nullptr, answer, defined);
        }
    };
} // namespace

runtime::ai::blackboard& runtime::scripting::blackboard_ref::resolve() const
{
    const std::shared_ptr<ai::blackboard* const> held = board.lock();
    if (!held)
    {
        raise("the blackboard is gone: its behaviour tree was replaced or destroyed");
    }
    return **held;
}

sol::object runtime::scripting::blackboard_value_to_lua(const sol::state_view& lua, const ai::blackboard_value& value)
{
    return std::visit(
        [&lua](const auto& held) -> sol::object
        {
            using held_type = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<held_type, std::monostate>)
            {
                return sol::make_object(lua, sol::lua_nil);
            }
            else if constexpr (std::is_same_v<held_type, node_handle>)
            {
                node* target = held.get();
                return target != nullptr ? sol::make_object(lua, make_node_ref(*target))
                                         : sol::make_object(lua, sol::lua_nil);
            }
            else
            {
                return sol::make_object(lua, held);
            }
        },
        value);
}

runtime::ai::blackboard_value runtime::scripting::blackboard_value_from_lua(const sol::object& value)
{
    switch (value.get_type())
    {
    case sol::type::none:
    case sol::type::lua_nil:
        return std::monostate{};
    case sol::type::boolean:
        return value.as<bool>();
    case sol::type::number:
        return value.as<double>();
    case sol::type::string:
        return value.as<std::string>();
    default:
        break;
    }
    if (value.is<core::math::vec3>())
    {
        return value.as<core::math::vec3>();
    }
    if (value.is<node_ref>())
    {
        return value.as<node_ref>().resolve().handle();
    }
    raise("a blackboard holds nil, a boolean, a number, a string, a vec3 or a node, not a " +
          std::string{sol::type_name(value.lua_state(), value.get_type())});
}

std::unique_ptr<runtime::ai::task> runtime::scripting::make_script_leaf(const engine_services* services,
                                                                        const assets::behavior_tree_node& leaf,
                                                                        bool condition,
                                                                        std::string& error)
{
    script_host::state* host =
        services != nullptr && services->scripts != nullptr ? services->scripts->get_state() : nullptr;
    if (host == nullptr)
    {
        error = "there is no script host";
        return nullptr;
    }
    // A script that does not load yet (logged) makes a leaf that fails
    // until it does: hot reload re-binds it then.
    script_class& script = host->acquire(leaf.script);
    return std::make_unique<script_leaf>(*host, script, condition);
}

namespace runtime::scripting
{
    namespace
    {
        // A utility input written in Lua: its function, called with the agent and its blackboard.
        struct lua_utility_input
        {
            script_host::state* host{nullptr};
            sol::protected_function function;
            std::string name;

            std::optional<double> operator()(const ai::utility_context& context) const
            {
                sol::state_view lua{host->lua};
                const std::array<sol::object, 2> args{
                    sol::make_object(lua, make_node_ref(context.owner)),
                    sol::make_object(lua, blackboard_ref{context.board.weak_self()}),
                };
                sol::object result;
                std::string error;
                if (!host->call_function(function, args, error, &result))
                {
                    LOG_ERR("the utility input '%s' failed: %s", name.c_str(), error.c_str());
                    return std::nullopt;
                }
                if (result.get_type() == sol::type::number)
                {
                    return result.as<double>();
                }
                if (result.get_type() == sol::type::boolean)
                {
                    return result.as<bool>() ? 1.0 : 0.0;
                }
                return std::nullopt;
            }
        };

        // The blackboard of @p agent's behaviour tree, else its state tree; null for neither.
        ai::blackboard* blackboard_of(node& agent)
        {
            if (behavior_tree_component* tree = agent.get_component<behavior_tree_component>())
            {
                if (ai::blackboard* board = tree->board())
                {
                    return board;
                }
            }
            if (state_tree_component* tree = agent.get_component<state_tree_component>())
            {
                return tree->board();
            }
            return nullptr;
        }

        // The options of @p options, a Lua list of tables of a name and a utility object's fields, with their names.
        std::vector<assets::utility_option> utility_options_of(const sol::table& options,
                                                               std::vector<std::string>& names)
        {
            std::string error;
            const std::optional<std::string> text = to_json_text(options, error);
            if (!text.has_value())
            {
                raise("ai.score: the options are not plain data: " + error);
            }
            nlohmann::json list = nlohmann::json::parse(*text, nullptr, false);
            if (list.is_object() && list.empty())
            {
                list = nlohmann::json::array();
            }
            if (!list.is_array())
            {
                raise("ai.score: the options are not a list");
            }
            std::vector<assets::utility_option> read;
            for (std::size_t i = 0; i < list.size(); ++i)
            {
                const nlohmann::json& option = list[i];
                const std::string where = "option " + std::to_string(i + 1);
                const auto name = option.is_object() ? option.find("name") : option.end();
                if (!option.is_object() || name == option.end() || !name->is_string())
                {
                    raise("ai.score: " + where + " is not a table with a name");
                }
                nlohmann::json utility = nlohmann::json::object();
                for (const char* key : {"weight", "considerations"})
                {
                    if (const auto it = option.find(key); it != option.end())
                    {
                        utility[key] = *it;
                    }
                }
                assets::utility_option made;
                if (!assets::read_utility_option(utility, where, "ai.score", made, error))
                {
                    raise("ai.score: " + error);
                }
                names.push_back(name->get<std::string>());
                read.push_back(std::move(made));
            }
            return read;
        }
    } // namespace

    void forget_utility_inputs(script_host::state& host)
    {
        for (const std::string& name : host.utility_inputs)
        {
            const ai::utility_input_function* function = ai::leaf_registry::instance().find_input(name);
            if (function != nullptr && function->target<lua_utility_input>() != nullptr)
            {
                ai::unregister_utility_input(name);
            }
        }
        host.utility_inputs.clear();
    }
} // namespace runtime::scripting

void runtime::scripting::bind_ai(script_host::state& host)
{
#if ALPHA_WITH_PHYSICS
    // perception: the noises gameplay makes, and the seers' debug drawing.
    const script_host::state* owner = &host;
    sol::table perception = host.lua.create_named_table("perception");
    const auto world_of = [owner]() -> ai::perception_world&
    {
        if (owner->services == nullptr || owner->services->perception == nullptr)
        {
            raise("there is no perception in this engine");
        }
        return *owner->services->perception;
    };
    perception["noise"] = [world_of](const core::math::dvec3& position, float radius, const sol::object& source)
    {
        node* made_by = nullptr;
        if (source.valid() && source.get_type() != sol::type::lua_nil && source.get_type() != sol::type::none)
        {
            if (!source.is<node_ref>())
            {
                raise("perception.noise: the source is a node, not a " +
                      std::string{sol::type_name(source.lua_state(), source.get_type())});
            }
            made_by = &source.as<node_ref>().resolve();
        }
        world_of().emit_noise(position, radius, made_by);
    };
    perception["set_debug_draw"] = [world_of](bool enabled) { world_of().set_debug_draw(enabled); };
    perception["debug_draw"] = [world_of]() { return world_of().debug_draw(); };
#endif

    // ai: environment queries run for a node, answered to a callback.
    const script_host::state* asker = &host;
    sol::table ai_table = host.lua.create_named_table("ai");
    const auto queries_of = [asker]() -> ai::query_system&
    {
        if (asker->services == nullptr || asker->services->queries == nullptr)
        {
            raise("there are no environment queries in this engine");
        }
        return *asker->services->queries;
    };
    ai_table["query"] =
        [queries_of, asker](const std::string& path, const node_ref& owner, sol::protected_function done)
    {
        node& querier = owner.resolve();
        std::string error;
        std::shared_ptr<const assets::env_query> query =
            ai::load_env_query(path, asker->services != nullptr ? asker->services->asset_database : nullptr, &error);
        if (query == nullptr)
        {
            raise("ai.query: " + error);
        }
        ai::query_request request;
        request.query = std::move(query);
        request.owner = &querier;
        return queries_of().run(std::move(request),
                                [done = std::move(done), path](const ai::query_result& result)
                                {
                                    sol::state_view lua{done.lua_state()};
                                    sol::table items = lua.create_table(static_cast<int>(result.items.size()), 0);
                                    for (std::size_t i = 0; i < result.items.size(); ++i)
                                    {
                                        const ai::query_item& item = result.items[i];
                                        sol::table entry = lua.create_table(0, 3);
                                        entry["position"] = item.position;
                                        if (node* found = item.node.get())
                                        {
                                            entry["node"] = make_node_ref(*found);
                                        }
                                        entry["score"] = item.score;
                                        items[i + 1] = entry;
                                    }
                                    const sol::protected_function_result answer = done(items);
                                    if (!answer.valid())
                                    {
                                        const sol::error failure = answer;
                                        LOG_ERR(
                                            "ai.query: the callback of %s failed: %s", path.c_str(), failure.what());
                                    }
                                });
    };
    ai_table["cancel"] = [queries_of](ai::query_id id) { return queries_of().cancel(id); };
    ai_table["running"] = [queries_of](ai::query_id id) { return queries_of().running(id); };
    ai_table["set_debug_draw"] = [queries_of](bool enabled) { queries_of().set_debug_draw(enabled); };
    ai_table["debug_draw"] = [queries_of]() { return queries_of().debug_draw(); };
    // ai.log(node, text): a line about node in the AI recorder (tools builds); whether one took it.
    ai_table["log"] = [](const node_ref& agent, const std::string& text)
    {
        node& about = agent.resolve();
        const engine_services* services = services_of(about);
        if (services == nullptr || services->ai_recorder == nullptr)
        {
            return false;
        }
        services->ai_recorder->log(about, text);
        return true;
    };

    // ai.score(owner, options[, board]): the best option's name (nil when none scores above 0) and each one's score.
    ai_table["score"] = [](const node_ref& owner,
                           const sol::table& options,
                           sol::optional<blackboard_ref> board,
                           sol::this_state state) -> std::tuple<sol::object, sol::table>
    {
        node& agent = owner.resolve();
        std::vector<std::string> names;
        std::vector<assets::utility_option> read = utility_options_of(options, names);
        ai::blackboard empty;
        const ai::blackboard* scored_board = &empty;
        if (board.has_value())
        {
            scored_board = &board->resolve();
        }
        else if (ai::blackboard* held = blackboard_of(agent))
        {
            scored_board = held;
        }
        const ai::utility_context context{agent, *scored_board, services_of(agent)};
        const std::vector<float> scores = ai::score_options(read, context);
        sol::state_view lua{state};
        sol::table by_name = lua.create_table(0, static_cast<int>(scores.size()));
        for (std::size_t i = 0; i < scores.size(); ++i)
        {
            by_name[names[i]] = scores[i];
        }
        const std::optional<std::size_t> best = ai::best_option(scores);
        sol::object chosen =
            best.has_value() ? sol::make_object(lua, names[*best]) : sol::make_object(lua, sol::lua_nil);
        return {chosen, by_name};
    };

    // ai.register_input(name, function(node, blackboard)): a utility input written in Lua.
    script_host::state* inputs_host = &host;
    ai_table["register_input"] = [inputs_host](const std::string& name, const sol::protected_function& function)
    {
        if (name.empty())
        {
            raise("ai.register_input: the name is empty");
        }
        ai::register_utility_input(name, lua_utility_input{inputs_host, function, name});
        if (std::find(inputs_host->utility_inputs.begin(), inputs_host->utility_inputs.end(), name) ==
            inputs_host->utility_inputs.end())
        {
            inputs_host->utility_inputs.push_back(name);
        }
    };
    ai_table["unregister_input"] = [inputs_host](const std::string& name)
    {
        std::erase(inputs_host->utility_inputs, name);
        return ai::unregister_utility_input(name);
    };

    // smart_objects: finding, claiming, using and releasing the slots of smart objects.
    sol::table smart = host.lua.create_named_table("smart_objects");
    const auto objects_of = [asker]() -> ai::smart_objects&
    {
        if (asker->services == nullptr || asker->services->smart_objects == nullptr)
        {
            raise("there are no smart objects in this engine");
        }
        return *asker->services->smart_objects;
    };
    // smart_objects.find{action, tags, position, radius, max}: the offered slots, the nearest first.
    smart["find"] = [objects_of](const sol::table& options, sol::this_state state)
    {
        ai::smart_object_filter filter;
        const sol::optional<std::string> action = options["action"];
        filter.action = action.value_or(std::string{});
        const sol::object tags = options["tags"];
        if (tags.get_type() == sol::type::string)
        {
            filter.tags = split_names(tags.as<std::string>());
        }
        else if (tags.get_type() == sol::type::table)
        {
            for (const auto& [key, value] : tags.as<sol::table>())
            {
                if (value.get_type() == sol::type::string)
                {
                    filter.tags.push_back(value.as<std::string>());
                }
            }
        }
        const sol::object position = options["position"];
        if (position.is<core::math::dvec3>())
        {
            filter.center = position.as<core::math::dvec3>();
        }
        const sol::optional<float> radius = options["radius"];
        filter.radius = radius.value_or(0.0f);
        const sol::optional<std::size_t> most = options["max"];
        filter.max_results = most.value_or(std::size_t{0});
        sol::state_view lua{state};
        sol::table found = lua.create_table();
        for (const ai::smart_object_slot_ref& slot : objects_of().find(filter))
        {
            node* object = slot.object.get();
            node* at = slot.slot.get();
            if (object == nullptr || at == nullptr)
            {
                continue;
            }
            sol::table entry = lua.create_table(0, 4);
            entry["object"] = make_node_ref(*object);
            entry["slot"] = make_node_ref(*at);
            entry["position"] = slot.position;
            entry["distance"] = slot.distance;
            found.add(entry);
        }
        return found;
    };
    // smart_objects.claim(slot, user[, action]): the claim's id, or nil when the slot is not offered.
    smart["claim"] = [objects_of](const node_ref& slot,
                                  const node_ref& user,
                                  const sol::optional<std::string>& action,
                                  sol::this_state state) -> sol::object
    {
        const ai::smart_object_claim claim =
            objects_of().claim(slot.resolve(), user.resolve(), action.value_or(std::string{}));
        return claim != 0 ? sol::make_object(state, claim) : sol::make_object(state, sol::lua_nil);
    };
    smart["use"] = [objects_of](ai::smart_object_claim claim) { return objects_of().use(claim); };
    smart["release"] = [objects_of](ai::smart_object_claim claim) { return objects_of().release(claim); };
    smart["release_all"] = [objects_of](const node_ref& user) { return objects_of().release_all(user.resolve()); };
    // smart_objects.claim_on(slot): the claim held on slot, or nil.
    smart["claim_on"] = [objects_of](const node_ref& slot, sol::this_state state) -> sol::object
    {
        const ai::smart_object_claim claim = objects_of().claim_on(slot.resolve());
        return claim != 0 ? sol::make_object(state, claim) : sol::make_object(state, sol::lua_nil);
    };
    // smart_objects.user(claim): the node holding claim, or nil.
    smart["user"] = [objects_of](ai::smart_object_claim claim, sol::this_state state) -> sol::object
    {
        node* user = objects_of().user_of(claim);
        return user != nullptr ? sol::make_object(state, make_node_ref(*user)) : sol::make_object(state, sol::lua_nil);
    };
    smart["offered"] = [objects_of](const node_ref& slot) { return objects_of().offered(slot.resolve()); };
    smart["set_debug_draw"] = [objects_of](bool enabled) { objects_of().set_debug_draw(enabled); };
    smart["debug_draw"] = [objects_of]() { return objects_of().debug_draw(); };

    sol::table types = host.lua.registry()["alphaengine.script_types"];
    sol::usertype<blackboard_ref> type = types.new_usertype<blackboard_ref>("blackboard", sol::no_constructor);
    lua_State* lua = type.lua_state();
    // board:get(key): the value under key, or nil.
    type["get"] = function_member(lua,
                                  [](const blackboard_ref& self, const std::string& key, sol::this_state state)
                                  {
                                      const ai::blackboard& board = self.resolve();
                                      const ai::blackboard_value* value = board.find(key);
                                      return value != nullptr ? blackboard_value_to_lua(sol::state_view{state}, *value)
                                                              : sol::make_object(sol::state_view{state}, sol::lua_nil);
                                  });
    // board:set(key, value): sets key; nil erases it.
    type["set"] = function_member(lua,
                                  [](const blackboard_ref& self, const std::string& key, const sol::object& value)
                                  { self.resolve().set(key, blackboard_value_from_lua(value)); });
    // board:has(key): whether key holds something (a node that still exists).
    type["has"] = function_member(
        lua, [](const blackboard_ref& self, const std::string& key) { return self.resolve().has(key); });
    // board:clear(key): erases key; with no key, every key.
    type["clear"] = function_member(lua,
                                    [](const blackboard_ref& self, sol::optional<std::string> key)
                                    {
                                        ai::blackboard& board = self.resolve();
                                        if (key.has_value())
                                        {
                                            board.erase(*key);
                                        }
                                        else
                                        {
                                            board.clear();
                                        }
                                    });
    // board:keys(): the keys, in order.
    type["keys"] = function_member(lua,
                                   [](const blackboard_ref& self, sol::this_state state)
                                   {
                                       sol::state_view view{state};
                                       sol::table keys = view.create_table();
                                       for (const auto& [key, value] : self.resolve().entries())
                                       {
                                           keys.add(key);
                                       }
                                       return keys;
                                   });
}
