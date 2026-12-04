// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/behavior_component.hpp>

#include <algorithm>
#include <cstddef>

#include <typeindex>
#include <typeinfo>
#include <utility>

#include <core/log.hpp>
#include <core/time.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/reflection.hpp>

namespace
{
    // The clock of the engine whose scene @p owner belongs to, or null in a
    // scene no engine created, whose behaviours then step by zero seconds.
    const core::time* clock_of(const runtime::node& owner)
    {
        const runtime::engine_services* services = runtime::services_of(owner);
        return services != nullptr ? services->time : nullptr;
    }
} // namespace

runtime::behavior_component::behavior_component(std::unique_ptr<behavior> logic) noexcept
{
    if (logic)
    {
        // A vector's first push_back may throw only on allocation failure,
        // which the noexcept turns into termination, as for any allocation
        // the engine cannot recover from.
        m_behaviors.push_back(entry{std::move(logic), 0});
    }
}

void runtime::behavior_component::enable(behavior& logic)
{
    if (!logic.m_enabled)
    {
        logic.m_enabled = true;
        logic.on_enable();
    }
}

void runtime::behavior_component::disable(behavior& logic)
{
    if (logic.m_enabled)
    {
        logic.m_enabled = false;
        logic.on_disable();
    }
}

bool runtime::behavior_component::begin_update(behavior& logic)
{
    if (!logic.m_enabled || logic.m_owner == nullptr || logic.m_owner->is_destroy_pending())
    {
        return false;
    }
    if (!logic.m_started)
    {
        logic.m_started = true;
        logic.on_start();
    }
    // on_start cannot disable the behaviour on the spot (set_active is
    // deferred inside a traversal), but check rather than assume.
    return logic.m_enabled;
}

template<typename Hook>
void runtime::behavior_component::update_each(node& owner, Hook hook)
{
    const component_store* store = owner.store();
    const uint64_t dispatch = store != nullptr ? store->dispatch_stamp() : 0;
    // Indexed, over the behaviours there when the call began: a hook may
    // add one (to this very component), which waits for the next walk —
    // skipped by its birth stamp inside a dispatch, and by the count when
    // driven by hand (node::update_subtree). Behaviours are only removed
    // with the whole component, which a hook defers, so nothing shifts.
    const std::size_t count = m_behaviors.size();
    for (std::size_t i = 0; i < count; ++i)
    {
        const entry& held = m_behaviors[i];
        if (dispatch != 0 && held.born == dispatch)
        {
            continue;
        }
        behavior& logic = *held.logic;
        if (begin_update(logic))
        {
            hook(logic);
        }
    }
}

void runtime::behavior_component::on_attach(node& owner)
{
    // A disabled node hides the component right after this (add_component
    // and the clone path both follow up with on_active_changed(false)), so
    // only an active one enables them here.
    const bool active = owner.is_effective_active();
    for (const entry& held : m_behaviors)
    {
        held.logic->m_owner = &owner;
        if (active)
        {
            enable(*held.logic);
        }
    }
}

runtime::behavior* runtime::behavior_component::add(node& owner, std::unique_ptr<behavior> logic)
{
    if (!logic)
    {
        return nullptr;
    }
    const component_store* store = owner.store();
    m_behaviors.push_back(entry{std::move(logic), store != nullptr ? store->dispatch_stamp() : 0});
    behavior& added = *m_behaviors.back().logic;
    added.m_owner = &owner;
    if (owner.is_effective_active())
    {
        enable(added);
    }
    return &added;
}

runtime::behavior*
runtime::behavior_component::insert(node& owner, std::size_t index, std::unique_ptr<behavior> logic, bool started)
{
    if (!logic)
    {
        return nullptr;
    }
    const std::size_t at = std::min(index, m_behaviors.size());
    const component_store* store = owner.store();
    const auto placed = m_behaviors.insert(m_behaviors.begin() + static_cast<std::ptrdiff_t>(at),
                                           entry{std::move(logic), store != nullptr ? store->dispatch_stamp() : 0});
    behavior& inserted = *placed->logic;
    inserted.m_owner = &owner;
    inserted.m_started = started;
    if (owner.is_effective_active())
    {
        enable(inserted);
    }
    return &inserted;
}

void runtime::behavior_component::remove(std::size_t index)
{
    if (index >= m_behaviors.size())
    {
        return;
    }
    // Taken out first, so a hook that adds a behaviour does not move it.
    std::unique_ptr<behavior> logic = std::move(m_behaviors[index].logic);
    m_behaviors.erase(m_behaviors.begin() + static_cast<std::ptrdiff_t>(index));
    disable(*logic);
    logic->on_destroy();
}

void runtime::behavior_component::on_fixed_update(node& owner)
{
    if (m_behaviors.empty())
    {
        return;
    }
    const core::time* clock = clock_of(owner);
    const double step = clock != nullptr ? clock->fixed_delta_time() : 0.0;
    update_each(owner, [step](behavior& logic) { logic.on_fixed_update(step); });
}

void runtime::behavior_component::on_update(node& owner)
{
    if (m_behaviors.empty())
    {
        return;
    }
    // The frame's game time: the real delta at the time scale.
    const core::time* clock = clock_of(owner);
    const double delta = clock != nullptr ? clock->delta_time() : 0.0;
    update_each(owner, [delta](behavior& logic) { logic.on_update(delta); });
}

void runtime::behavior_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    // Indexed: on_enable may add a behaviour, which add enables itself.
    const std::size_t count = m_behaviors.size();
    for (std::size_t i = 0; i < count; ++i)
    {
        behavior& logic = *m_behaviors[i].logic;
        if (active)
        {
            enable(logic);
        }
        else
        {
            disable(logic);
        }
    }
}

void runtime::behavior_component::on_destroy()
{
    // Indexed, and to whatever count the hooks leave: a behaviour's
    // on_disable or on_destroy may add another, which is destroyed with
    // the rest.
    for (std::size_t i = 0; i < m_behaviors.size(); ++i)
    {
        behavior& logic = *m_behaviors[i].logic;
        disable(logic);
        logic.on_destroy();
    }
    // Delete them here, while the node and the scene they reached through
    // are still alive, rather than whenever the store frees the slot.
    m_behaviors.clear();
}

std::optional<runtime::behavior_component> runtime::behavior_component::clone(const engine_services* services) const
{
    const type_registry& registry = default_type_registry();
    behavior_component copy;
    for (const entry& held : m_behaviors)
    {
        const behavior& source = *held.logic;
        std::unique_ptr<behavior> logic;
        const type_info* registered = registry.find(std::type_index{typeid(source)});
        if (registered != nullptr && registered->category == type_category::behavior && registered->create_behavior)
        {
            logic = registered->create_behavior(services);
            if (logic != nullptr &&
                !registered->copy(dynamic_cast<const void*>(&source), dynamic_cast<void*>(logic.get()), services))
            {
                LOG_WRN("runtime::behavior_component: a field of behaviour '%s' could not be copied to the clone",
                        registered->name.c_str());
            }
        }
        else
        {
            logic = source.clone();
        }
        if (!logic)
        {
            LOG_WRN("runtime::behavior_component: behaviour type '%s' has no registered name and does not implement "
                    "clone(); left off the clone",
                    typeid(source).name());
            continue;
        }
        copy.m_behaviors.push_back(entry{std::move(logic), 0});
    }
    if (copy.m_behaviors.empty() && !m_behaviors.empty())
    {
        return std::nullopt;
    }
    return copy;
}
