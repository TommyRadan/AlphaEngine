// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ai"

#include <runtime/ai/smart_objects.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <alpha/config.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/math.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/smart_object_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/nav_agent_component.hpp>
#endif

namespace runtime
{
    std::vector<std::string> split_names(std::string_view list)
    {
        std::vector<std::string> names;
        std::size_t start = 0;
        while (start <= list.size())
        {
            std::size_t end = list.find(',', start);
            end = end == std::string_view::npos ? list.size() : end;
            std::string_view name = list.substr(start, end - start);
            while (!name.empty() && name.front() == ' ')
            {
                name.remove_prefix(1);
            }
            while (!name.empty() && name.back() == ' ')
            {
                name.remove_suffix(1);
            }
            if (!name.empty())
            {
                names.emplace_back(name);
            }
            start = end + 1;
        }
        return names;
    }
} // namespace runtime

namespace runtime::ai
{
    namespace
    {
        namespace math = core::math;

        bool lists(std::string_view list, std::string_view name)
        {
            const std::vector<std::string> names = split_names(list);
            return std::find(names.begin(), names.end(), name) != names.end();
        }

        // The way a slot's user faces: the node's forward axis across the ground.
        math::vec3 facing_of(const node& slot)
        {
            const math::dmat4 matrix = slot.world_matrix();
            const math::vec4 axis = math::relative_to(matrix, slot.world_position()) *
                                    math::vec4{math::world_forward.x, math::world_forward.y, 0.0f, 0.0f};
            const math::vec3 flat{axis.x, axis.y, 0.0f};
            const float length = math::length(flat);
            return length > 1e-5f ? flat / length : math::world_forward;
        }

        bool usable(const node& target)
        {
            return target.is_effective_active() && !target.is_destroy_pending();
        }
    } // namespace

    std::string_view smart_object_event_name(smart_object_event_kind kind) noexcept
    {
        switch (kind)
        {
        case smart_object_event_kind::claimed:
            return "claimed";
        case smart_object_event_kind::used:
            return "used";
        case smart_object_event_kind::released:
            return "released";
        }
        return {};
    }

    node* smart_object_of(node& slot) noexcept
    {
        for (node* at = &slot; at != nullptr; at = at->parent())
        {
            if (at->get_component<smart_object_component>() != nullptr)
            {
                return at;
            }
        }
        return nullptr;
    }

    struct smart_objects::impl
    {
        struct claim_record
        {
            smart_object_claim id{0};
            node_handle slot;
            node_handle object;
            node_handle user;
            std::string action;
            bool used{false};
        };

        struct cooldown
        {
            node_handle slot;
            double until{0.0};
        };

        scene_manager* scenes{nullptr};
        core::event_bus* events{nullptr};
        std::vector<claim_record> records;
        std::vector<cooldown> cooldowns;
        smart_object_claim next_id{1};
        double clock{0.0};
        bool debug_draw{false};

        const claim_record* record_of(smart_object_claim id) const
        {
            const auto it = std::find_if(
                records.begin(), records.end(), [id](const claim_record& record) { return record.id == id; });
            return id != 0 && it != records.end() ? &*it : nullptr;
        }

        // Whether a record's nodes are all there.
        static bool alive(const claim_record& record)
        {
            const node* slot = record.slot.get();
            return slot != nullptr && !slot->is_destroy_pending() && record.object.is_valid() &&
                   record.user.is_valid() && !record.user.get()->is_destroy_pending();
        }

        bool cooling(const node_handle& slot) const
        {
            return std::any_of(cooldowns.begin(),
                               cooldowns.end(),
                               [&](const cooldown& entry) { return entry.slot == slot && entry.until > clock; });
        }

        bool held(const node_handle& slot) const
        {
            return std::any_of(records.begin(),
                               records.end(),
                               [&](const claim_record& record) { return record.slot == slot && alive(record); });
        }

        void emit(smart_object_event_kind kind, const claim_record& record) const
        {
            if (events == nullptr)
            {
                return;
            }
            events->emit<smart_object_event>(smart_object_event{
                kind, record.id, record.object.get(), record.slot.get(), record.user.get(), record.action});
        }

        // Takes the record @p at out, starts its slot's cooldown and emits its release.
        void release_at(std::size_t at)
        {
            const claim_record record = records[at];
            records.erase(records.begin() + static_cast<std::ptrdiff_t>(at));
            node* object = record.object.get();
            const smart_object_component* settings =
                object != nullptr ? object->get_component<smart_object_component>() : nullptr;
            if (settings != nullptr && settings->cooldown > 0.0f)
            {
                std::erase_if(cooldowns, [&](const cooldown& entry) { return entry.slot == record.slot; });
                cooldowns.push_back(cooldown{record.slot, clock + static_cast<double>(settings->cooldown)});
            }
            emit(smart_object_event_kind::released, record);
        }

        // Whether @p slot offers @p filter's action and tags.
        static bool matches(const node& slot,
                            const smart_object_slot_component& settings,
                            const smart_object_component& object,
                            const smart_object_filter& filter)
        {
            if (!filter.action.empty() && !lists(settings.actions, filter.action))
            {
                return false;
            }
            return std::all_of(filter.tags.begin(),
                               filter.tags.end(),
                               [&](const std::string& tag)
                               { return lists(settings.tags, tag) || lists(object.tags, tag); }) &&
                   slot.is_effective_active();
        }

        void collect(scene& within, const smart_object_filter& filter, std::vector<smart_object_slot_ref>& out) const
        {
            within.each<smart_object_slot_component>(
                [&](node& slot, smart_object_slot_component& settings)
                {
                    node* object = smart_object_of(slot);
                    const smart_object_component* object_settings =
                        object != nullptr ? object->get_component<smart_object_component>() : nullptr;
                    if (object_settings == nullptr || !object_settings->enabled || !usable(slot) || !usable(*object) ||
                        !matches(slot, settings, *object_settings, filter) || held(slot.handle()) ||
                        cooling(slot.handle()))
                    {
                        return;
                    }
                    const math::dvec3 position = slot.world_position();
                    const double distance = math::length(position - filter.center);
                    if (filter.radius > 0.0f && distance > static_cast<double>(filter.radius))
                    {
                        return;
                    }
                    out.push_back(
                        smart_object_slot_ref{object->handle(), slot.handle(), position, facing_of(slot), distance});
                });
        }

        static void finish(const smart_object_filter& filter, std::vector<smart_object_slot_ref>& found)
        {
            std::sort(found.begin(),
                      found.end(),
                      [](const smart_object_slot_ref& a, const smart_object_slot_ref& b)
                      {
                          if (a.distance != b.distance)
                          {
                              return a.distance < b.distance;
                          }
                          return a.slot.slot < b.slot.slot;
                      });
            if (filter.max_results > 0 && found.size() > filter.max_results)
            {
                found.resize(filter.max_results);
            }
        }

        void draw() const
        {
            if constexpr (rendering_engine::debug_draw::enabled)
            {
                if (!debug_draw || scenes == nullptr)
                {
                    return;
                }
                for (std::size_t index = 0; index < scenes->scene_count(); ++index)
                {
                    scene& each = scenes->scene_at(index);
                    rendering_engine::render_world* world = each.world();
                    if (!scenes->is_enabled(each) || world == nullptr)
                    {
                        continue;
                    }
                    each.each<smart_object_slot_component>(
                        [&](node& slot, smart_object_slot_component&)
                        {
                            const math::vec3 at = slot.world_position() + math::dvec3{0.0, 0.0, 0.1};
                            const auto record = std::find_if(records.begin(),
                                                             records.end(),
                                                             [&](const claim_record& entry)
                                                             { return entry.slot == slot.handle() && alive(entry); });
                            math::vec3 colour{0.5f, 0.5f, 0.5f};
                            if (record != records.end())
                            {
                                colour = math::vec3{1.0f, 0.2f, 0.15f};
                                const math::vec3 user = record->user.get()->world_position();
                                rendering_engine::debug_draw::line(
                                    *world, at, user + math::vec3{0.0f, 0.0f, 1.0f}, colour);
                            }
                            else
                            {
                                node* object = smart_object_of(slot);
                                const smart_object_component* settings =
                                    object != nullptr ? object->get_component<smart_object_component>() : nullptr;
                                if (settings != nullptr && settings->enabled && usable(slot) && !cooling(slot.handle()))
                                {
                                    colour = math::vec3{0.2f, 1.0f, 0.3f};
                                }
                            }
                            rendering_engine::debug_draw::arrow(*world, at, at + facing_of(slot) * 0.5f, colour);
                        });
                }
            }
        }
    };

    smart_objects::smart_objects() : m_impl{std::make_unique<impl>()} {}

    smart_objects::~smart_objects() = default;

    void smart_objects::set_scenes(scene_manager* scenes) noexcept
    {
        m_impl->scenes = scenes;
    }

    void smart_objects::set_event_bus(core::event_bus* events) noexcept
    {
        m_impl->events = events;
    }

    std::vector<smart_object_slot_ref> smart_objects::find(const smart_object_filter& filter) const
    {
        std::vector<smart_object_slot_ref> found;
        if (m_impl->scenes != nullptr)
        {
            for (std::size_t index = 0; index < m_impl->scenes->scene_count(); ++index)
            {
                scene& each = m_impl->scenes->scene_at(index);
                if (m_impl->scenes->is_enabled(each))
                {
                    m_impl->collect(each, filter, found);
                }
            }
        }
        impl::finish(filter, found);
        return found;
    }

    std::vector<smart_object_slot_ref> smart_objects::find_in(scene& within, const smart_object_filter& filter) const
    {
        std::vector<smart_object_slot_ref> found;
        m_impl->collect(within, filter, found);
        impl::finish(filter, found);
        return found;
    }

    bool smart_objects::offered(const node& slot) const
    {
        node& target = const_cast<node&>(slot);
        const smart_object_slot_component* settings = target.get_component<smart_object_slot_component>();
        node* object = settings != nullptr ? smart_object_of(target) : nullptr;
        const smart_object_component* object_settings =
            object != nullptr ? object->get_component<smart_object_component>() : nullptr;
        return object_settings != nullptr && object_settings->enabled && usable(slot) && usable(*object) &&
               !m_impl->held(slot.handle()) && !m_impl->cooling(slot.handle());
    }

    smart_object_claim smart_objects::claim(node& slot, node& user, std::string_view action)
    {
        impl& self = *m_impl;
        const smart_object_slot_component* settings = slot.get_component<smart_object_slot_component>();
        if (settings == nullptr || !offered(slot) || (!action.empty() && !lists(settings->actions, action)))
        {
            return 0;
        }
        // A claim whose user went since the last update gives way, released first.
        for (std::size_t at = 0; at < self.records.size(); ++at)
        {
            if (self.records[at].slot == slot.handle())
            {
                self.release_at(at);
                break;
            }
        }
        impl::claim_record record;
        record.id = self.next_id++;
        record.slot = slot.handle();
        record.object = smart_object_of(slot)->handle();
        record.user = user.handle();
        record.action = std::string{action};
        self.records.push_back(record);
        self.emit(smart_object_event_kind::claimed, record);
        return record.id;
    }

    bool smart_objects::use(smart_object_claim claim)
    {
        impl& self = *m_impl;
        const auto it = std::find_if(self.records.begin(),
                                     self.records.end(),
                                     [claim](const impl::claim_record& record) { return record.id == claim; });
        if (claim == 0 || it == self.records.end() || !impl::alive(*it))
        {
            return false;
        }
        it->used = true;
        const impl::claim_record record = *it;
        self.emit(smart_object_event_kind::used, record);
        return true;
    }

    bool smart_objects::release(smart_object_claim claim)
    {
        impl& self = *m_impl;
        const auto it = std::find_if(self.records.begin(),
                                     self.records.end(),
                                     [claim](const impl::claim_record& record) { return record.id == claim; });
        if (claim == 0 || it == self.records.end())
        {
            return false;
        }
        self.release_at(static_cast<std::size_t>(it - self.records.begin()));
        return true;
    }

    std::size_t smart_objects::release_all(const node& user)
    {
        std::vector<smart_object_claim> held;
        for (const impl::claim_record& record : m_impl->records)
        {
            if (record.user == user.handle())
            {
                held.push_back(record.id);
            }
        }
        for (const smart_object_claim id : held)
        {
            release(id);
        }
        return held.size();
    }

    smart_object_claim smart_objects::claim_on(const node& slot) const
    {
        for (const impl::claim_record& record : m_impl->records)
        {
            if (record.slot == slot.handle() && impl::alive(record))
            {
                return record.id;
            }
        }
        return 0;
    }

    node* smart_objects::user_of(smart_object_claim claim) const
    {
        const impl::claim_record* record = m_impl->record_of(claim);
        return record != nullptr ? record->user.get() : nullptr;
    }

    node* smart_objects::slot_of(smart_object_claim claim) const
    {
        const impl::claim_record* record = m_impl->record_of(claim);
        return record != nullptr ? record->slot.get() : nullptr;
    }

    bool smart_objects::in_use(smart_object_claim claim) const
    {
        const impl::claim_record* record = m_impl->record_of(claim);
        return record != nullptr && record->used;
    }

    std::size_t smart_objects::claims() const noexcept
    {
        return m_impl->records.size();
    }

    void smart_objects::update(float delta_seconds)
    {
        impl& self = *m_impl;
        self.clock += static_cast<double>(delta_seconds);
        std::erase_if(self.cooldowns,
                      [&](const impl::cooldown& entry) { return entry.until <= self.clock || !entry.slot.is_valid(); });
        // Released one at a time: a listener may claim or release in turn.
        for (bool released = true; released;)
        {
            released = false;
            for (std::size_t at = 0; at < self.records.size(); ++at)
            {
                if (!impl::alive(self.records[at]))
                {
                    self.release_at(at);
                    released = true;
                    break;
                }
            }
        }
        self.draw();
    }

    void smart_objects::set_debug_draw(bool enabled) noexcept
    {
        m_impl->debug_draw = enabled;
    }

    bool smart_objects::debug_draw() const noexcept
    {
        return m_impl->debug_draw;
    }

    namespace
    {
        // The built-in use_smart_object task (see make_use_smart_object_task).
        struct use_smart_object_task final : task
        {
            enum class phase : std::uint8_t
            {
                walking,
                entering,
                looping,
                exiting,
            };

            smart_objects* system{nullptr};
            smart_object_claim held{0};
            node_handle slot;
            phase at{phase::walking};
            double waited{0.0};
            double wait_for{0.0};
            bool warned{false};

            use_smart_object_task() = default;
            use_smart_object_task(const use_smart_object_task&) = delete;
            use_smart_object_task& operator=(const use_smart_object_task&) = delete;
            use_smart_object_task(use_smart_object_task&&) = delete;
            use_smart_object_task& operator=(use_smart_object_task&&) = delete;

            ~use_smart_object_task() override
            {
                if (system != nullptr && held != 0)
                {
                    system->release(held);
                }
            }

            status give_up(task_context& context, const char* why)
            {
                if (!warned)
                {
                    warned = true;
                    LOG_WRN("behaviour tree of '%s': use_smart_object %s", context.owner.name().c_str(), why);
                }
                return status::failure;
            }

            // Plays the animation @p name on the owner's animator: a trigger of its graph, fired at once, or else
            // one of its clips; the seconds it lasts (0 for a trigger, a loop or none).
            double play(task_context& context, const std::string& name, bool looped)
            {
                animator_component* animator = context.owner.get_component<animator_component>();
                if (name.empty() || animator == nullptr)
                {
                    return 0.0;
                }
                if (animation::graph_instance* graph = animator->graph())
                {
                    graph->set_trigger(name);
                    return 0.0;
                }
                const std::size_t clip = animator->find_clip(name);
                if (clip == no_clip)
                {
                    LOG_WRN("smart object slot of '%s': its user's animator has no trigger or clip '%s'",
                            context.owner.name().c_str(),
                            name.c_str());
                    return 0.0;
                }
                animator->play(clip, 0.2f, looped ? playback::loop : playback::once);
                return looped ? 0.0 : static_cast<double>(animator->clips()[clip]->duration());
            }

            const smart_object_slot_component* slot_settings() const
            {
                node* target = slot.get();
                return target != nullptr ? target->get_component<smart_object_slot_component>() : nullptr;
            }

            void face(task_context& context, const node& target)
            {
                const math::vec3 forward = facing_of(target);
                context.owner.transform.set_rotation(math::vec3{0.0f, 0.0f, std::atan2(forward.y, forward.x)});
            }

            status start(task_context& context) override
            {
                system = context.services != nullptr ? context.services->smart_objects : nullptr;
                if (system == nullptr)
                {
                    return give_up(context, "has no smart objects subsystem to claim from");
                }
                const std::string action = context.arg_string("action");
                node* target = nullptr;
                if (const std::string key = context.arg_string("key"); !key.empty())
                {
                    target = context.board.get_node(key);
                }
                else
                {
                    smart_object_filter filter;
                    filter.action = action;
                    filter.tags = split_names(context.arg_string("tags"));
                    filter.center = context.owner.world_position();
                    filter.radius = static_cast<float>(context.arg_number("radius", 20.0));
                    filter.max_results = 1;
                    const std::vector<smart_object_slot_ref> found = system->find(filter);
                    target = found.empty() ? nullptr : found.front().slot.get();
                }
                held = target != nullptr ? system->claim(*target, context.owner, action) : 0;
                if (held == 0)
                {
                    return status::failure;
                }
                slot = target->handle();
                at = phase::walking;
                waited = 0.0;
#if ALPHA_WITH_PHYSICS
                if (nav_agent_component* agent = context.owner.get_component<nav_agent_component>())
                {
                    agent->set_destination(target->world_position());
                    return status::running;
                }
#endif
                context.owner.set_world_position(target->world_position());
                return update(context);
            }

            status update(task_context& context) override
            {
                node* target = slot.get();
                const smart_object_slot_component* settings = slot_settings();
                if (target == nullptr || settings == nullptr || system->user_of(held) != &context.owner)
                {
                    held = 0;
                    return status::failure;
                }
                waited += static_cast<double>(context.delta_seconds);
                switch (at)
                {
                case phase::walking:
                {
#if ALPHA_WITH_PHYSICS
                    if (nav_agent_component* agent = context.owner.get_component<nav_agent_component>())
                    {
                        const core::math::dvec3 offset = target->world_position() - context.owner.world_position();
                        if (!agent->arrived() && std::hypot(offset.x, offset.y) > 0.3)
                        {
                            return status::running;
                        }
                        agent->stop();
                    }
#endif
                    face(context, *target);
                    system->use(held);
                    wait_for = play(context, settings->enter, false);
                    waited = 0.0;
                    at = phase::entering;
                    return status::running;
                }
                case phase::entering:
                    if (waited < wait_for)
                    {
                        return status::running;
                    }
                    play(context, settings->loop, true);
                    wait_for = context.arg_number("duration", 0.0);
                    waited = 0.0;
                    at = phase::looping;
                    return status::running;
                case phase::looping:
                    if (wait_for <= 0.0 || waited < wait_for)
                    {
                        return status::running;
                    }
                    wait_for = play(context, settings->exit, false);
                    waited = 0.0;
                    at = phase::exiting;
                    return status::running;
                case phase::exiting:
                    if (waited < wait_for)
                    {
                        return status::running;
                    }
                    system->release(held);
                    held = 0;
                    return status::success;
                }
                return status::failure;
            }

            void stop(task_context& context) override
            {
#if ALPHA_WITH_PHYSICS
                if (at == phase::walking)
                {
                    if (nav_agent_component* agent = context.owner.get_component<nav_agent_component>())
                    {
                        agent->stop();
                    }
                }
#else
                (void)context;
#endif
                if (system != nullptr && held != 0)
                {
                    system->release(held);
                }
                held = 0;
            }
        };
    } // namespace

    std::unique_ptr<task> make_use_smart_object_task()
    {
        return std::make_unique<use_smart_object_task>();
    }
} // namespace runtime::ai
