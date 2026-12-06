// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/scene_manager.hpp>

#include <algorithm>
#include <utility>

#include <core/log.hpp>
#include <core/profiler.hpp>
#include <runtime/scene.hpp>

namespace
{
    const core::string_id& persistent_name()
    {
        static const core::string_id name{"persistent"};
        return name;
    }

    // Commands one scene queues on another during a drain send the drain
    // round again; a pair that keeps doing so would never let a frame end,
    // so the drain gives up after this many rounds and leaves the remainder
    // for the next drain.
    constexpr int k_max_cross_scene_rounds = 8;
} // namespace

runtime::scene_manager::scene_manager(rendering_engine::render_world& world, const engine_services* services)
    : m_world{&world}, m_services{services}
{
    m_scenes.push_back(entry{persistent_name(), std::make_unique<runtime::scene>()});
    m_scenes.front().scene->set_world(m_world);
    m_scenes.front().scene->set_services(m_services);
    m_active = m_scenes.front().scene.get();
}

runtime::scene_manager::~scene_manager()
{
    // Newest first, the persistent scene last: a later scene may hold nodes
    // linked under an earlier one's.
    while (!m_scenes.empty())
    {
        m_scenes.pop_back();
    }
}

void runtime::scene_manager::init()
{
    m_scenes.front().scene->init();
}

void runtime::scene_manager::quit()
{
    for (std::size_t index = m_scenes.size(); index-- > 1;)
    {
        destroy(index);
    }
    m_active = m_scenes.front().scene.get();
    m_scenes.front().scene->quit();
}

void runtime::scene_manager::fixed_update()
{
    walk_scenes([](runtime::scene& scene) { scene.fixed_update(); });
}

void runtime::scene_manager::update()
{
    walk_scenes([](runtime::scene& scene) { scene.update(); });
}

void runtime::scene_manager::propagate_transforms()
{
    walk_scenes([](runtime::scene& scene) { scene.propagate_transforms(); });
}

void runtime::scene_manager::walk_scenes(void (*walk)(runtime::scene&))
{
    m_updating = true;
    // Indexed: a hook or command may load a scene mid-loop, appending here;
    // it gets its first walk right away. Scenes on their way out are
    // skipped.
    for (std::size_t index = 0; index < m_scenes.size(); ++index)
    {
        if (!m_scenes[index].unload_pending)
        {
            walk(*m_scenes[index].scene);
        }
    }
    m_updating = false;
}

void runtime::scene_manager::apply_deferred()
{
    // A command may unload a scene, its own included; the unload waits for
    // every drain to finish.
    m_updating = true;

    // Every scene drains, a scene on its way out included, before any
    // retired node is freed: a command one scene holds may name a node that
    // another scene destroyed earlier in the same drain. A command may queue
    // on a scene that has already drained, so the drain goes round until
    // every queue is quiet.
    bool drained = true;
    bool quiet = false;
    for (int round = 0; round < k_max_cross_scene_rounds && drained && !quiet; ++round)
    {
        // Indexed: a command may load a scene, appending here.
        for (std::size_t index = 0; index < m_scenes.size(); ++index)
        {
            // False on a traversal in progress or a command that keeps
            // re-queueing; the scene has logged which.
            drained = m_scenes[index].scene->drain_commands() && drained;
        }
        quiet = std::all_of(m_scenes.begin(),
                            m_scenes.end(),
                            [](const entry& loaded) { return loaded.scene->pending_command_count() == 0; });
    }

    if (drained && !quiet)
    {
        LOG_ERR("runtime::scene_manager::apply_deferred: the scenes kept queueing commands on each other for %d "
                "rounds; the rest waits for the next drain",
                k_max_cross_scene_rounds);
    }
    if (drained && quiet)
    {
        for (const entry& loaded : m_scenes)
        {
            loaded.scene->free_doomed();
        }
    }
    // Otherwise the retired nodes stay allocated (detached, component-less)
    // until a drain completes: a command left over may still name one.

    m_updating = false;
    apply_pending_unloads();
}

runtime::scene& runtime::scene_manager::load(core::string_id name, load_mode mode)
{
    PROFILE_SCOPE("scene_manager: load");
    ++m_load_count;
    runtime::scene* scene = find(name);
    if (scene == nullptr)
    {
        m_scenes.push_back(entry{name, std::make_unique<runtime::scene>()});
        scene = m_scenes.back().scene.get();
        scene->set_world(m_world);
        scene->set_services(m_services);
        scene->init();
        LOG_INF("Loaded scene '%s'%s", name.c_str(), mode == load_mode::additive ? " (additive)" : "");
    }
    else if (entry* existing = find_entry(*scene))
    {
        existing->unload_pending = false;
    }

    if (mode == load_mode::single)
    {
        for (std::size_t index = 1; index < m_scenes.size(); ++index)
        {
            if (m_scenes[index].scene.get() != scene && !m_scenes[index].tool)
            {
                m_scenes[index].unload_pending = true;
            }
        }
        m_active = scene;
        if (!busy())
        {
            apply_pending_unloads();
        }
    }
    return *scene;
}

bool runtime::scene_manager::unload(core::string_id name)
{
    runtime::scene* scene = find(name);
    if (scene == nullptr)
    {
        LOG_WRN("runtime::scene_manager::unload: no scene '%s' is loaded", name.c_str());
        return false;
    }
    return unload(*scene);
}

bool runtime::scene_manager::unload(runtime::scene& scene)
{
    entry* target = find_entry(scene);
    if (target == nullptr)
    {
        LOG_WRN("runtime::scene_manager::unload: the scene is not loaded here");
        return false;
    }
    if (target == &m_scenes.front())
    {
        LOG_WRN("runtime::scene_manager::unload: the persistent scene cannot be unloaded");
        return false;
    }
    target->unload_pending = true;
    if (!busy())
    {
        apply_pending_unloads();
    }
    return true;
}

runtime::scene* runtime::scene_manager::find(core::string_id name) noexcept
{
    for (entry& candidate : m_scenes)
    {
        if (candidate.name == name && !candidate.tool)
        {
            return candidate.scene.get();
        }
    }
    return nullptr;
}

core::string_id runtime::scene_manager::name_of(const runtime::scene& scene) const noexcept
{
    const entry* found = find_entry(scene);
    return found != nullptr ? found->name : core::string_id{};
}

runtime::scene& runtime::scene_manager::persistent_scene() noexcept
{
    return *m_scenes.front().scene;
}

runtime::scene& runtime::scene_manager::active_scene() noexcept
{
    return *m_active;
}

void runtime::scene_manager::set_active_scene(runtime::scene& scene)
{
    if (find_entry(scene) == nullptr)
    {
        LOG_ERR("runtime::scene_manager::set_active_scene: the scene is not loaded here");
        return;
    }
    m_active = &scene;
}

void runtime::scene_manager::set_enabled(runtime::scene& scene, bool enabled)
{
    // The root's active flag drives every component below it through
    // on_active_changed; that is what takes the scene's meshes, lights and
    // cameras out of the renderer's registries (and puts them back).
    if (scene.is_traversing())
    {
        scene.defer_set_active(scene.root, enabled);
    }
    else
    {
        scene.root.set_active(enabled);
    }
}

bool runtime::scene_manager::is_enabled(const runtime::scene& scene) const noexcept
{
    return scene.root.is_active();
}

void runtime::scene_manager::set_tool_scene(runtime::scene& scene, bool tool)
{
    entry* target = find_entry(scene);
    if (target == nullptr)
    {
        LOG_ERR("runtime::scene_manager::set_tool_scene: the scene is not loaded here");
        return;
    }
    if (target == &m_scenes.front())
    {
        if (tool)
        {
            LOG_WRN("runtime::scene_manager::set_tool_scene: the persistent scene is always the game's");
        }
        return;
    }
    target->tool = tool;
}

bool runtime::scene_manager::is_tool_scene(const runtime::scene& scene) const noexcept
{
    const entry* found = find_entry(scene);
    return found != nullptr && found->tool;
}

std::size_t runtime::scene_manager::scene_count() const noexcept
{
    return m_scenes.size();
}

runtime::scene& runtime::scene_manager::scene_at(std::size_t index) noexcept
{
    return *m_scenes[index].scene;
}

core::string_id runtime::scene_manager::name_at(std::size_t index) const noexcept
{
    return m_scenes[index].name;
}

runtime::scene_manager::entry* runtime::scene_manager::find_entry(const runtime::scene& scene) noexcept
{
    for (entry& candidate : m_scenes)
    {
        if (candidate.scene.get() == &scene)
        {
            return &candidate;
        }
    }
    return nullptr;
}

const runtime::scene_manager::entry* runtime::scene_manager::find_entry(const runtime::scene& scene) const noexcept
{
    for (const entry& candidate : m_scenes)
    {
        if (candidate.scene.get() == &scene)
        {
            return &candidate;
        }
    }
    return nullptr;
}

bool runtime::scene_manager::busy() const noexcept
{
    if (m_updating)
    {
        return true;
    }
    for (const entry& candidate : m_scenes)
    {
        if (candidate.scene->is_traversing())
        {
            return true;
        }
    }
    return false;
}

void runtime::scene_manager::apply_pending_unloads()
{
    for (std::size_t index = m_scenes.size(); index-- > 1;)
    {
        if (index < m_scenes.size() && m_scenes[index].unload_pending)
        {
            destroy(index);
        }
    }
}

void runtime::scene_manager::destroy(std::size_t index)
{
    entry doomed = std::move(m_scenes[index]);
    m_scenes.erase(m_scenes.begin() + static_cast<std::ptrdiff_t>(index));

    // Hand the active role on first, so nothing reached from the teardown
    // below sees a dying active scene: to the newest scene of the game left,
    // which is the persistent one when no other remains.
    if (m_active == doomed.scene.get())
    {
        m_active = m_scenes.front().scene.get();
        for (std::size_t newest = m_scenes.size(); newest-- > 1;)
        {
            if (!m_scenes[newest].tool)
            {
                m_active = m_scenes[newest].scene.get();
                break;
            }
        }
    }

    doomed.scene->quit();
    LOG_INF("Unloaded scene '%s'", doomed.name.c_str());
}
