// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lua_state.hpp
 * @brief The Lua side of the scripting subsystem, shared by the scripting
 *        implementation units.
 *
 * Private to the implementation files under runtime/scripting: this is the
 * one header that pulls in Lua and sol2, and the build hands their include
 * directories and sol2's configuration to those units only (root
 * CMakeLists.txt), so no other translation unit can — or needs to —
 * include it.
 */

#pragma once

// Lua's C API before sol2, so the Lua headers sol2 looks for resolve to
// these (their include guards are set) whatever else is on the system.
extern "C"
{
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <sol/sol.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/guid.hpp>
#include <core/input_simulation.hpp>
#include <core/math/dvec3.hpp>
#include <core/os/directory_watcher.hpp>
#include <core/subscription.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scheduler.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_debugger.hpp>
#include <runtime/scripting/script_host.hpp>

namespace core::math
{
    // Lua has one vec3, which holds doubles (math::dvec3, bound as "vec3" in
    // runtime/scripting/math_bindings.cpp). These sol2 customisations carry
    // every float vec3 a binding takes or returns through it: pushed as a
    // widened dvec3, read as a narrowed one, so bindings written against
    // float vectors need no change and a script's vectors keep a double's
    // precision between them.
    template<typename Handler>
    bool sol_lua_check(sol::types<vec3>, lua_State* state, int index, Handler&& handler, sol::stack::record& tracking)
    {
        return sol::stack::check<dvec3>(state, index, std::forward<Handler>(handler), tracking);
    }

    inline vec3 sol_lua_get(sol::types<vec3>, lua_State* state, int index, sol::stack::record& tracking)
    {
        return vec3{sol::stack::get<const dvec3&>(state, index, tracking)};
    }

    inline int sol_lua_push(sol::types<vec3>, lua_State* state, const vec3& value)
    {
        return sol::stack::push(state, dvec3{value});
    }
} // namespace core::math

namespace core
{
    struct event_bus;
    struct input_settings;
} // namespace core

namespace platform
{
    struct window;
} // namespace platform

namespace rendering_engine
{
    struct environment_probe;
    class render_texture;
} // namespace rendering_engine

namespace rendering_engine
{
    struct material;
} // namespace rendering_engine

namespace runtime::physics
{
    struct world;
} // namespace runtime::physics

namespace runtime::navigation
{
    struct query_filter;
} // namespace runtime::navigation

namespace runtime
{
    struct engine_services;
    struct scene;
    struct node;

    namespace scripting
    {
        /**
         * @brief Aborts the binding being run with a Lua error carrying
         *        @p message.
         *
         * Throws; sol2 turns the exception into a Lua error at the binding
         * boundary, and the host's message handler adds the calling script's
         * file and line. Only for code running under a binding.
         */
        [[noreturn]] void raise(const std::string& message);

        /** @brief @p parts one after the other, built in one string: for messages composed in a loop. */
        inline std::string join(std::initializer_list<std::string_view> parts)
        {
            std::string text;
            for (const std::string_view part : parts)
            {
                text += part;
            }
            return text;
        }

        /** @brief A node as a script holds it: the node's @ref node_handle, never a raw pointer. */
        struct node_ref
        {
            node_handle handle;

            /** @brief The node, or @c nullptr once it has been destroyed. */
            node* get() const noexcept
            {
                return handle.get();
            }

            /** @brief The node; @ref raise when it has been destroyed. */
            node& resolve() const;
        };

        /** @brief A handle to @p target for a script. */
        node_ref make_node_ref(node& target);

        /**
         * @brief A scene as a script holds it: the handle of the scene's
         *        root, which lives exactly as long as the scene.
         */
        struct scene_ref
        {
            node_handle root;

            /** @brief The scene; @ref raise when it has been unloaded. */
            scene& resolve() const;
        };

        /**
         * @brief A component as a script holds it: its node's handle and its
         *        registered type, the component found again on every use.
         */
        struct component_ref
        {
            node_ref owner;
            /** @brief The type, registered with @ref default_type_registry (which never frees an entry). */
            const type_info* type{nullptr};
        };

        /**
         * @brief An asset as a script holds it (@c assets.texture and its
         *        siblings): what it is, how a component field names it, and,
         *        once loaded, a share of the asset that keeps it resident for
         *        as long as the handle lives.
         */
        struct asset_handle
        {
            /** @brief @c "mesh", @c "texture", @c "audio" or @c "font": the asset type a field names (@c
             * field_info::asset_type). */
            std::string kind;
            /** @brief The reference an asset field takes: a VFS path, or a mesh's reference. */
            std::string reference;
            /** @brief The GUID of the file, when the asset database knows it. */
            std::optional<core::guid> guid;
            /** @brief The loaded asset; null when nothing was loaded (no renderer to load a mesh, texture or font on).
             */
            std::shared_ptr<const void> resource;
        };

        /** @brief A render texture as a script holds it (@c render.create_texture): a share of the texture. */
        struct render_texture_handle
        {
            /** @brief Never null. */
            std::shared_ptr<rendering_engine::render_texture> texture;
        };

        /** @brief A material instance as a script holds it (@c materials.create): a share of the instance. */
        struct material_handle
        {
            /** @brief Never null. */
            std::shared_ptr<rendering_engine::material> instance;
        };

        /**
         * @brief Gives the mesh component @p mesh, not yet attached, @p material
         *        to draw its mesh with (@c add_component("mesh", { material = handle })).
         */
        void give_mesh_material(void* mesh, const material_handle& material);

        /** @brief @p value, a value of @p field, as a Lua value: an enumerator by name, an object as a table. */
        sol::object field_to_lua(const sol::state_view& lua, const field_info& field, const field_value& value);

        /**
         * @brief @p value as a value of @p field; @ref raise, naming the
         *        value as @p where, when it is of another kind.
         */
        field_value field_from_lua(const field_info& field, const sol::object& value, const std::string& where);

        /** @brief One entry of a script's @c properties table. */
        struct script_property
        {
            std::string name;
            field_kind kind{field_kind::number};
            /** @brief The declared default. */
            sol::object initial;
            /** @brief A number declared as an integer, restored as one when it still is one. */
            bool integer{false};
        };

        /**
         * @brief The bit of @ref script_class::hooks for the lifecycle hook
         *        named @p hook, or 0 for a name that is not a lifecycle hook.
         */
        std::uint32_t hook_bit(std::string_view hook) noexcept;

        /**
         * @brief What runs a script besides its behaviours (a behaviour tree
         *        leaf, runtime/scripting/script_leaf.hpp): listed in its
         *        @ref script_class::users, re-bound when the script reloads
         *        and detached when the host goes down.
         */
        struct script_user
        {
            /**
             * @brief The script loaded again (or for the first time);
             *        @p previous is the properties it declared before.
             */
            virtual void rebind(const std::vector<script_property>& previous) = 0;

            /** @brief The host goes down: let go of the Lua state, and stay idle from then on. */
            virtual void detach() = 0;

        protected:
            script_user() = default;
            ~script_user() = default;
            script_user(const script_user&) = default;
            script_user& operator=(const script_user&) = default;
            script_user(script_user&&) = default;
            script_user& operator=(script_user&&) = default;
        };

        /** @brief One loaded script, shared by every behaviour running it. */
        struct script_class
        {
            /** @brief The VFS path, normalised; the key the host finds it by. */
            std::string path;
            /** @brief The canonical key of the file it was read from, for the hot-reload watcher; empty for none. */
            std::string file_key;
            /** @brief What the script returned; invalid until it has loaded. */
            sol::table table;
            /** @brief The metatable of every behaviour's @c self: its @c __index is @ref table. */
            sol::table instance_meta;
            /** @brief The declared properties, in name order. */
            std::vector<script_property> properties;
            /**
             * @brief The lifecycle hooks the class defines, as @ref hook_bit
             *        bits, found when it loads: a function under the hook's
             *        name in @ref table or in the tables its metatables'
             *        @c __index chain leads to. A behaviour calls only these,
             *        so a hook a script does not define costs no protected
             *        call; a hook assigned to a behaviour's own @c self is
             *        not one of them.
             */
            std::uint32_t hooks{0};
            /** @brief Every behaviour running the script (loaded or waiting for it to load). */
            std::vector<lua_behavior*> behaviors;
            /** @brief Everything else running the script (loaded or waiting for it to load). */
            std::vector<script_user*> users;
            bool loaded{false};

            /** @brief The property named @p name, or @c nullptr. */
            const script_property* find_property(std::string_view name) const noexcept;

            /** @brief Whether the class defines the hook named @p hook (always true for one that is not a lifecycle
             * hook). */
            bool defines(std::string_view hook) const noexcept;
        };

        /** @brief @p value as a field value of @p property's kind, or @c std::nullopt when it is of another kind. */
        std::optional<field_value> to_field_value(const sol::object& value, const script_property& property);

        /** @brief @p value as a Lua value for @p property, or @c std::nullopt when it is of another kind. */
        std::optional<sol::object>
        to_lua_value(const sol::state_view& lua, const field_value& value, const script_property& property);

        /** @brief A copy of @p value that shares nothing mutable with it (a vector is copied, not aliased). */
        sol::object copy_value(const sol::state_view& lua, const sol::object& value);

        /**
         * @brief A function member of a usertype (a method, or a function the type's table offers, such as
         *        @c vec3.cross): @p function made into a Lua function once, which every lookup of the member hands
         *        out, as a read-only property.
         *
         * sol2 makes a new closure each time a script looks up a function bound to a usertype directly, so
         * @c v:length() or @c vec3.cross(a, b) would allocate on every call; a member bound through this helper
         * allocates nothing to be looked up. Being read-only, it also refuses an assignment through a value
         * (@c v.length = 1), which would otherwise replace it for every value of the type. @p lua is the state
         * the usertype lives in (@c type.lua_state()). The function is pushed as a function, never as a userdata
         * of its type: sol2 names a callable userdata's metatable after its type, which two lambdas of one
         * signature in one function share, so they would both call the first.
         */
        template<typename F>
        auto function_member(lua_State* lua, F&& function)
        {
            sol::object made = sol::make_object(lua, sol::as_function(std::forward<F>(function)));
            return sol::readonly_property([made] { return made; });
        }

        /** @brief Registers the math types: vec2, vec3, vec4, quat, mat4. */
        void bind_math(sol::state& lua);

        /**
         * @brief Registers nodes, scenes, components, @c input (over @p input,
         *        with the mouse settings of @p settings, the defaults when it
         *        is null), @c time (over @p clock) and @c log (and @c print).
         */
        void bind_world(sol::state& lua,
                        core::input& input,
                        core::time& clock,
                        const core::input_settings* settings = nullptr);

        /**
         * @brief Registers the @c physics table: raycasts and overlap queries
         *        on @p host's physics world.
         */
        void bind_physics(script_host::state& host);

        /** @brief Registers the @c navigation table over @p host's navigation (with the engine's physics). */
        void bind_navigation(script_host::state& host);

        /**
         * @brief A navigation filter as Lua writes it (with the engine's physics):
         *        @c {agent_type = "dog", include = {"walk"}, exclude = {"door"}, costs = {swamp = 5}},
         *        every key optional; an error on a key of the wrong kind.
         */
        navigation::query_filter read_query_filter(const sol::table& table);

        /** @brief @p filter as a Lua table of the form @ref read_query_filter reads. */
        sol::table write_query_filter(sol::state_view lua, const navigation::query_filter& filter);

        /**
         * @brief Registers the @c audio table: the mixer's buses (volume,
         *        mute, level), ducking rules, snapshots and saving the bus
         *        volumes to the user's settings, over @p host's services.
         */
        void bind_audio(script_host::state& host);

        /** @brief Registers the @c events table over @p host's listeners, and the @c engine table (@c quit). */
        void bind_events(script_host::state& host);

        /**
         * @brief Adds the @c simulate table to @c input: keys, the mouse and virtual gamepads pressed on
         *        @p host's event bus (core/input_simulation.hpp), through a simulator @p host keeps. After
         *        @ref bind_world; nothing without an event bus.
         */
        void bind_input_simulation(script_host::state& host);

        /**
         * @brief Adds the UI widget methods to the node type (@c add_panel,
         *        @c add_label, @c ui) and registers the widget type, with
         *        its callbacks over @p host. After @ref bind_world.
         */
        void bind_ui(script_host::state& host);

        /**
         * @brief Registers the @c settings table over the engine's settings (@p host's services): read, set
         *        and saved to the user's settings file by key; nothing without the engine's settings.
         */
        void bind_settings(script_host::state& host);

        /** @brief Registers the @c localization table over @p host's localization. */
        void bind_localization(script_host::state& host);
        void bind_content(script_host::state& host);

        /** @brief Registers the @c crowd table over @p host's crowds. */
        void bind_crowd(script_host::state& host);

        /** @brief Lua's @c net table: servers and clients on the network transport (with the engine's networking). */
        void bind_networking(script_host::state& host);

        /** @brief Registers the @c world table over @p host's world streamer. */
        void bind_world_streaming(script_host::state& host);

        /** @brief Registers the @c wind table over @p host's wind (runtime/wind.hpp). */
        void bind_wind(script_host::state& host);

        /** @brief Registers the @c time_of_day table over the time of day of @p host's scenes. */
        void bind_time_of_day(script_host::state& host);

        /**
         * @brief Registers the @c scenes and @c prefab tables over @p host's
         *        scene manager, and adds @c name and @c enabled to the scene
         *        type. After @ref bind_world.
         */
        void bind_scenes(script_host::state& host);

        /** @brief Registers the @c assets table and the asset handle type over @p host's asset subsystems. */
        void bind_assets(script_host::state& host);

        /**
         * @brief Registers the @c materials table and the material handle
         *        type over @p host's renderer, and adds @c material to the
         *        node type. After @ref bind_assets.
         */
        void bind_materials(script_host::state& host);

        /**
         * @brief Registers the @c render table and the environment handle
         *        type over @p host's renderer. After @ref bind_world.
         */
        void bind_render(script_host::state& host);

        /**
         * @brief Adds @c add_lines and @c add_points to the node type. After
         *        @ref bind_world and @ref bind_materials.
         */
        void bind_renderables(script_host::state& host);

        /**
         * @brief Registers the @c saves table over @p host's save games
         *        (runtime/save_game.hpp) and forwards their
         *        @c save_finished events as @c "save_written" and
         *        @c "save_loaded". After @ref bind_events.
         */
        void bind_saves(script_host::state& host);

        /**
         * @brief @p value as JSON text, the form a save game holds a
         *        script's state in: @c nil, booleans, numbers, strings, the
         *        math values (@c vec2, @c vec3, @c vec4, @c quat) and tables
         *        of them, a sequence as an array and any other table as an
         *        object with string keys; @c std::nullopt, with @p error
         *        set, for anything else (a function, a node, a cycle).
         */
        std::optional<std::string> to_json_text(const sol::object& value, std::string& error);

        /** @brief The Lua value of @p text, JSON in the form @ref to_json_text writes; nil when it is not JSON. */
        sol::object from_json_text(sol::state_view lua, std::string_view text);

        /**
         * @brief A behaviour tree's blackboard as a script holds it: a weak
         *        reference, an error to use once the blackboard is gone
         *        (runtime/ai/blackboard.hpp).
         */
        struct blackboard_ref
        {
            std::weak_ptr<ai::blackboard* const> board;

            /** @brief The blackboard; @ref raise when it is gone. */
            ai::blackboard& resolve() const;
        };

        /** @brief @p value as Lua sees it: nil, a boolean, a number, a string, a @c vec3 or a node. */
        sol::object blackboard_value_to_lua(const sol::state_view& lua, const ai::blackboard_value& value);

        /** @brief @p value as a blackboard holds it; @ref raise for a Lua value it cannot hold. */
        ai::blackboard_value blackboard_value_from_lua(const sol::object& value);

        /** @brief The @c blackboard handle type and the behaviour tree leaves written in Lua. */
        void bind_ai(script_host::state& host);

        /** @brief Unregisters the utility input functions @p host's scripts registered (@c ai.register_input). */
        void forget_utility_inputs(script_host::state& host);

        /**
         * @brief Registers the @c gameplay table and the player and game
         *        state handle types over @p host's gameplay framework, adds
         *        @c pawn and @c spawn_point to the node type and the pawn's
         *        component methods. After @ref bind_ai and the component
         *        bindings.
         */
        void bind_gameplay(script_host::state& host);

        /** @brief Registers the component handle type, into @p types. */
        void bind_components(sol::state& lua, sol::table& types);

        /**
         * @brief Adds the component methods to the node type: @c add_component,
         *        @c get_component, @c has_component, @c remove_component and
         *        @c components.
         */
        void bind_node_components(sol::usertype<node_ref>& type);
    } // namespace scripting

    /** @brief One scripted behaviour's Lua side. */
    struct lua_behavior::instance
    {
        /** @brief The host's Lua side; null when there is no script (or the host is gone). */
        script_host::state* host{nullptr};
        /** @brief The script, owned by the host; null when there is none (or the host is gone). */
        scripting::script_class* script{nullptr};
        /** @brief The behaviour's @c self; invalid until the script has loaded. */
        sol::table self;
        /** @brief @c self.node is set (a hook has run on the attached behaviour). */
        bool node_bound{false};
        /** @brief The script's @c on_start has run. */
        bool started{false};
        /** @brief The script's @c on_enable ran more recently than its @c on_disable. */
        bool enabled{false};
        /** @brief An error stopped the behaviour. */
        bool failed{false};
        /** @brief What waits for the script's @c on_start to have run (@c lua_behavior::after_start). */
        std::vector<std::function<void()>> after_start;
        /**
         * @brief The state a save game restored that waits for the script's
         *        @c on_start, as JSON text, which a save taken meanwhile
         *        holds in place of what @c on_save would give.
         */
        std::optional<std::string> pending_state;
        /** @brief The game data version @ref pending_state was written in. */
        std::int64_t pending_version{1};
    };

    namespace scripting
    {
        /**
         * @brief The limits the host's Lua state runs under (see
         *        @ref script_host::init), and what has been spent of them.
         *
         * The state's allocator and its instruction-count hook both reach it
         * through the allocator's user data (@c lua_getallocf), so it lives
         * as long as the state. The limits apply only while @ref armed: inside
         * a call into a script.
         */
        struct script_budget
        {
            /** @brief The most instructions one call may run; 0 for no limit. */
            std::uint64_t instruction_limit{0};
            /** @brief Instructions the current call has run, in steps of the hook's interval. */
            std::uint64_t instructions{0};
            /** @brief The most bytes the state may hold; 0 for no limit. */
            std::size_t memory_limit{0};
            /** @brief Bytes the state holds. */
            std::size_t memory_used{0};
            /** @brief Blocks the state has allocated since it was created (a resize is not one). */
            std::uint64_t allocations{0};
            /** @brief A call into a script is running, so the limits apply. */
            bool armed{false};
            /** @brief The debugger the hook hands line events and the message handler errors to; null for none. */
            script_debugger* debugger{nullptr};
        };

        /**
         * @brief Arms @p budget for one call into a script: a fresh instruction
         *        count, restored with the arming on destruction, so a call
         *        nested in another (a script attaching a script, whose hooks
         *        run at once) gets a budget of its own and hands the outer
         *        one back.
         */
        class budget_scope
        {
        public:
            explicit budget_scope(script_budget& budget) noexcept
                : m_budget{budget}, m_instructions{budget.instructions}, m_armed{budget.armed}
            {
                m_budget.instructions = 0;
                m_budget.armed = true;
            }

            ~budget_scope()
            {
                m_budget.instructions = m_instructions;
                m_budget.armed = m_armed;
            }

            budget_scope(const budget_scope&) = delete;
            budget_scope& operator=(const budget_scope&) = delete;
            budget_scope(budget_scope&&) = delete;
            budget_scope& operator=(budget_scope&&) = delete;

        private:
            script_budget& m_budget;
            std::uint64_t m_instructions;
            bool m_armed;
        };
    } // namespace scripting

    struct script_host::state
    {
        /** @brief A state whose limits are @p limits (the spent counts are ignored). */
        explicit state(const scripting::script_budget& limits);

        /** @brief Declared before @ref lua, which allocates through it until it is closed. */
        scripting::script_budget budget;
        sol::state lua;
        std::map<std::string, std::unique_ptr<scripting::script_class>, std::less<>> scripts;
        /** @brief The script debugger (tools builds, when a port is set); null otherwise. */
        std::unique_ptr<scripting::script_debugger> debugger;

        /** @brief A directory holding loaded scripts, polled for changes (tools builds). */
        struct watch
        {
            std::string directory;
            core::os::directory_watcher watcher;
        };
        std::vector<watch> watches;
        double since_poll{0.0};
        /**
         * @brief Alive while the state is open, and released before it closes
         *        (declared after @ref lua): what holds a Lua reference
         *        outside the state, a UI view model say, watches it and
         *        abandons the reference once it is gone.
         */
        std::shared_ptr<int> alive{std::make_shared<int>(0)};

        /** @brief The script at @p path, loaded now if it is new (a failed load still returns it). */
        scripting::script_class& acquire(const std::string& path);

        /**
         * @brief Loads (or reloads) @p script from its file; false, with the
         *        error logged and @p script unchanged, when it does not load.
         */
        bool load(scripting::script_class& script);

        /**
         * @brief Loads @p script again and re-binds every behaviour, and every
         *        other user, running it; false when it did not load.
         */
        bool reload(scripting::script_class& script);

        /** @brief A fresh @c self for @p script: its metatable set, the property defaults copied in. */
        sol::table make_self(const scripting::script_class& script);

        /**
         * @brief Brings the properties of @p self, a @c self of @p script,
         *        to the script's declaration after a reload, @p previous
         *        being the one before: a property still declared with the
         *        same kind keeps its value, a new one starts at its default,
         *        one no longer declared is cleared. Everything else in
         *        @p self stays.
         */
        void refresh_properties(sol::table& self,
                                const scripting::script_class& script,
                                const std::vector<scripting::script_property>& previous);

        /**
         * @brief Calls @c self[hook](self[, *delta_time], args...) when @p self
         *        has such a function; false, with @p error set to the message
         *        and a traceback, when it raised an error.
         */
        bool call(const sol::table& self,
                  const char* hook,
                  const double* delta_time,
                  std::span<const sol::object> args,
                  std::string& error);

        /**
         * @brief Calls @p function(args...) under the message handler and the
         *        budget; false, with @p error set, when it raised an error.
         *        With @p result, it receives the function's first return value.
         */
        bool call_function(const sol::object& function,
                           std::span<const sol::object> args,
                           std::string& error,
                           sol::object* result = nullptr);

        /**
         * @brief Calls @p function(args...) as the other overload does, its
         *        first @c results.size() return values going to @p results.
         */
        bool call_function(const sol::object& function,
                           std::span<const sol::object> args,
                           std::string& error,
                           std::span<sol::object> results);

        /**
         * @brief Runs the hook @p hook of @p behavior's script (with
         *        @p delta_time first when non-null, then @p args) if the
         *        behaviour runs a script that defines it and no error has
         *        stopped it; an error stops it. The behaviour is the
         *        @ref running one while the hook runs.
         */
        static void
        invoke(lua_behavior& behavior, const char* hook, const double* delta_time, std::span<const sol::object> args);

        /**
         * @brief Runs the hook @p hook, with @p args, on every enabled
         *        scripted behaviour of @p target that runs on this host,
         *        starting one that has not started yet, in the order they were
         *        added.
         */
        void dispatch(node& target, const char* hook, std::span<const sol::object> args);

        /** @brief Stops @p behavior, logging @p error as raised by @p what. */
        static void fail(lua_behavior& behavior, const char* what, const std::string& error);

        /** @brief A function a script subscribed to an event with (@c events.on). */
        struct listener
        {
            std::uint64_t id{0};
            /** @brief The behaviour whose hook subscribed it; its listeners go with its script. */
            lua_behavior* owner{nullptr};
            sol::object function;
        };

        /** @brief The behaviour whose hook (or listener) is running, or @c nullptr outside one. */
        lua_behavior* running{nullptr};
        /**
         * @brief What runs Lua outside a behaviour's hook and holds what it presses through
         *        @c input.simulate until it goes (a behaviour tree's Lua leaf), or @c nullptr; @ref running
         *        comes first.
         */
        const void* caller{nullptr};
        /**
         * @brief The behaviours that set a UI document's Lua handlers (an animation's events and end), each
         *        handler's in a slot of its own, which @ref drop_listeners empties as its behaviour goes, so a
         *        handler never runs as a behaviour gone, or as one made later at its address. A slot whose handler
         *        has gone is swept as the next handler is set.
         */
        std::vector<std::weak_ptr<lua_behavior*>> handler_owners;
        /** @brief The listeners, by event name, in the order they subscribed. */
        std::map<std::string, std::vector<listener>, std::less<>> listeners;
        std::uint64_t next_listener_id{1};
        /** @brief How deeply @ref emit calls are nested, to stop an event that emits itself. */
        int emit_depth{0};
        /** @brief The engine's event bus, where the engine events and the contacts come from; null for none. */
        core::event_bus* events{nullptr};
        /** @brief What queues the input @c input.simulate presses on @ref events; null without a bus. */
        std::unique_ptr<core::input_simulator> input_simulator;
        /** @brief The physics world the queries run on; null for none. */
        physics::world* physics{nullptr};
        /** @brief The window, for turning cursor positions into UI pixels; null for none. */
        platform::window* window{nullptr};
        /**
         * @brief The engine's services, for the scene, prefab and asset APIs;
         *        null for none. Read on every use, since the engine names its
         *        asset database only once it has scanned the content root.
         */
        const engine_services* services{nullptr};

        /** @brief A scene load a script asked for (@c scenes.load), run once the frame's update is done. */
        struct scene_load
        {
            std::string reference;
            bool additive{false};
        };
        /** @brief The scene loads asked for since the last @ref apply_scene_loads, in the order they were asked. */
        std::vector<scene_load> scene_loads;

        /**
         * @brief Runs the scene loads scripts asked for, in order, and emits
         *        @c "scene_loaded" for each that loaded. Run by a system of
         *        the scheduler's @c update stage, after the deferred
         *        commands, when no scene is being walked.
         */
        void apply_scene_loads();

        /** @brief The click and hover callbacks a script set on the widget of one node. */
        struct widget_callbacks
        {
            node_handle node;
            sol::object on_click;
            /** @brief The behaviour whose hook set @ref on_click; null when there is none. */
            lua_behavior* click_owner{nullptr};
            sol::object on_hover;
            /** @brief The behaviour whose hook set @ref on_hover; null when there is none. */
            lua_behavior* hover_owner{nullptr};
            /** @brief The cursor was over the widget at the last mouse move. */
            bool hovered{false};
            /** @brief A function @c widget:on set for one of a document widget's events. */
            struct handler
            {
                /** @brief The event's name (@c runtime::ui_event_name, or @c runtime::ui_input_name). */
                std::string event;
                sol::object function;
                /** @brief The behaviour whose hook set it. */
                lua_behavior* owner{nullptr};
                /** @brief An input event's handler of the capture phase (runtime/ui_events.hpp). */
                bool capture{false};
            };
            /** @brief The functions @c widget:on set, in the order they were set. */
            std::vector<handler> handlers;
        };
        /** @brief The widget callbacks, in the order their widgets first got one. */
        std::vector<widget_callbacks> widgets;

        /**
         * @brief The environment a script made the renderer's (@c render.set_environment), kept alive while the
         *        renderer draws with it; cleared from the renderer when the host goes down.
         */
        std::shared_ptr<rendering_engine::environment_probe> environment;

        /** @brief A model a script spawns under a node once it has loaded (@c node:add_model). */
        struct model_spawn
        {
            /** @brief The behaviour whose hook asked for it; the spawn and its callback go with its script. */
            lua_behavior* owner{nullptr};
            /** @brief The pending spawn: a system of the scheduler that runs until it has spawned. */
            system_registration spawn;
            /** @brief Called with the model's bounds once it has spawned; nil for none. */
            sol::object on_spawned;
        };
        /** @brief The models scripts asked to spawn, held at stable addresses for their callbacks. */
        std::vector<std::unique_ptr<model_spawn>> model_spawns;

        /** @brief The host's subscriptions to the engine's event bus. */
        std::vector<core::subscription> bus_subscriptions;

        /**
         * @brief The utility input functions scripts registered
         *        (@c ai.register_input), which the host unregisters as it
         *        closes, unless C++ registered another under the name since.
         */
        std::vector<std::string> utility_inputs;

        /** @brief Subscribes @p function, owned by @p owner, to the event @p name; returns its id. */
        std::uint64_t subscribe(const std::string& name, lua_behavior& owner, sol::object function);

        /** @brief Removes the listener @p id; false when there is none. */
        bool unsubscribe(std::uint64_t id);

        /** @brief Removes every listener and widget callback @p owner set. */
        void drop_listeners(const lua_behavior& owner);

        /**
         * @brief Calls every listener of the event @p name with @p payload, in
         *        the order they subscribed; one that raises an error stops its
         *        behaviour. A listener subscribed or removed meanwhile is
         *        called from the next event on.
         */
        void emit(std::string_view name, const sol::object& payload);

        /** @brief Starts watching the directory of @p script's file, if it is a real file. */
        void watch_file(scripting::script_class& script);

        /**
         * @brief Adds @p delta_seconds (real time) and, every half second,
         *        reloads the scripts whose files changed.
         */
        void poll_changes(double delta_seconds);

        /** @brief Re-binds @p behavior to its reloaded script; @p previous is the properties it was bound to. */
        void rebind(lua_behavior& behavior, const std::vector<scripting::script_property>& previous);

        /** @brief Drops @p behavior's hold on the Lua state (on shutdown); it stays idle from then on. */
        static void detach(lua_behavior& behavior);

        /** @brief @p behavior's @c self, or nil when it runs no loaded script. */
        static sol::object self_of(const lua_behavior& behavior);

        /** @brief The script @p behavior runs, or @c nullptr when it runs none or the host is gone. */
        static const scripting::script_class* script_of(const lua_behavior& behavior);
    };
} // namespace runtime
