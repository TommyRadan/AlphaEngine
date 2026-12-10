// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/pass_list.hpp>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <unordered_set>
#include <utility>

#include <core/log.hpp>
#include <core/profiler.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>

namespace rendering_engine
{
    namespace
    {
        // Brackets one pass's accesses to the frame's store with the
        // declarations they are checked against (see
        // resource_store::set_declared_access).
        class declared_access_scope
        {
        public:
            declared_access_scope(resource_store* store, const char* pass_name, const pass_io_builder& declared)
                : m_store{store}
            {
                if (m_store != nullptr)
                {
                    m_store->set_declared_access(pass_name, &declared);
                }
            }

            declared_access_scope(const declared_access_scope&) = delete;
            declared_access_scope& operator=(const declared_access_scope&) = delete;

            ~declared_access_scope()
            {
                if (m_store != nullptr)
                {
                    m_store->set_declared_access(nullptr, nullptr);
                }
            }

        private:
            resource_store* m_store;
        };
    } // namespace

    void pass_list::import_external(std::string_view resource)
    {
        m_external.emplace_back(resource);
        m_graph_dirty = true;
    }

    size_t pass_list::index_of(std::string_view name) const
    {
        for (size_t i = 0; i < m_entries.size(); ++i)
        {
            if (name == m_entries[i].instance->name())
            {
                return i;
            }
        }
        return m_entries.size();
    }

    pass* pass_list::add(std::unique_ptr<pass> p, const pass_placement& placement)
    {
        if (p == nullptr)
        {
            return nullptr;
        }
        const char* name = p->name();
        if (index_of(name) != m_entries.size())
        {
            LOG_ERR("pass_list: a pass named '%s' is already in the list; the new one is not added", name);
            return nullptr;
        }

        entry added{};
        size_t position = m_entries.size();
        switch (placement.where)
        {
        case pass_placement::relation::in_stage:
            // Behind every pass of this stage and the stages before it.
            added.stage = placement.stage;
            position = 0;
            while (position < m_entries.size() && m_entries[position].stage <= placement.stage)
            {
                ++position;
            }
            break;
        case pass_placement::relation::before:
        case pass_placement::relation::after:
        {
            const size_t anchor = index_of(placement.anchor);
            if (anchor == m_entries.size())
            {
                LOG_ERR("pass_list: pass '%s' is placed %s '%s', which is not in the list; it is not added",
                        name,
                        placement.where == pass_placement::relation::before ? "before" : "after",
                        placement.anchor.c_str());
                return nullptr;
            }
            added.stage = m_entries[anchor].stage;
            position = anchor;
            if (placement.where == pass_placement::relation::after)
            {
                // Behind the passes placed after the same anchor earlier,
                // so they keep running in the order they were added.
                added.placed_after = placement.anchor;
                position = anchor + 1;
                while (position < m_entries.size() && m_entries[position].placed_after == placement.anchor)
                {
                    ++position;
                }
            }
            break;
        }
        }

        p->declare_io(added.declared);
        added.zone_name = core::string_id{p->name()}.c_str();
        added.instance = std::move(p);
        pass* result = added.instance.get();
        m_entries.insert(m_entries.begin() + static_cast<std::ptrdiff_t>(position), std::move(added));
        m_graph_dirty = true;
        return result;
    }

    bool pass_list::remove(std::string_view name)
    {
        const size_t index = index_of(name);
        if (index == m_entries.size())
        {
            return false;
        }
        m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index));
        m_graph_dirty = true;
        // A pass placed after the removed one keeps its place, but no
        // longer groups with a later pass placed after a new pass of that
        // name.
        for (entry& e : m_entries)
        {
            if (e.placed_after == name)
            {
                e.placed_after.clear();
            }
        }
        return true;
    }

    bool pass_list::set_enabled(std::string_view name, bool enabled)
    {
        const size_t index = index_of(name);
        if (index == m_entries.size())
        {
            return false;
        }
        if (m_entries[index].enabled != enabled)
        {
            m_entries[index].enabled = enabled;
            m_graph_dirty = true;
        }
        return true;
    }

    bool pass_list::enabled(std::string_view name) const
    {
        const size_t index = index_of(name);
        return index != m_entries.size() && m_entries[index].enabled;
    }

    bool pass_list::runs(std::string_view name) const
    {
        const size_t index = index_of(name);
        return index < m_graph.runs.size() && m_graph.runs[index];
    }

    void pass_list::compile()
    {
        std::vector<graph_pass> passes;
        passes.reserve(m_entries.size());
        for (const entry& e : m_entries)
        {
            passes.push_back({e.instance->name(), e.enabled, &e.declared});
        }
        m_graph = compile_frame_graph(passes, m_external);
        m_graph_dirty = false;

        std::string culled;
        for (size_t i = 0; i < m_entries.size(); ++i)
        {
            if (m_graph.culled[i])
            {
                culled += culled.empty() ? "" : ", ";
                culled += m_entries[i].instance->name();
            }
        }
        std::string async;
        for (const graph_async_pass& a : m_graph.async_passes)
        {
            async += async.empty() ? "" : ", ";
            async += m_entries[a.pass].instance->name();
            async += a.join != graph_async_pass::no_join
                         ? std::string{" (joined by "} + m_entries[a.join].instance->name() + ")"
                         : std::string{" (joined by the end of the frame)"};
        }
        if (async != m_logged_async)
        {
            LOG_INF("pass_list: can run on the async compute queue: %s", async.empty() ? "none" : async.c_str());
            m_logged_async = async;
        }
        if (culled != m_logged_culled)
        {
            if (culled.empty())
            {
                LOG_INF("pass_list: no pass is culled");
            }
            else
            {
                LOG_INF("pass_list: culled, since nothing that runs reads what they write: %s", culled.c_str());
            }
            m_logged_culled = culled;
        }
    }

    bool pass_list::compile_if_changed()
    {
        if (!m_graph_dirty)
        {
            return false;
        }
        compile();
        return true;
    }

    bool pass_list::validate() const
    {
        // A resource is "produced" once an imported external declares it or
        // an earlier pass writes it. Walking in list order, a read of an
        // unproduced resource means the list is mis-ordered (or a pass
        // forgot to declare a write) — exactly the class of bug a list
        // assembled by independent registrations can hide. An optional
        // read is flagged only when the resource's producer runs after it:
        // a later pass that writes it without reading it (a pass that reads
        // and writes it modifies it in place, it does not produce it). An
        // unordered read reads another time's value and is not checked.
        const auto produced_later = [this](size_t reader, const std::string& resource) -> const char*
        {
            for (size_t i = reader + 1; i < m_entries.size(); ++i)
            {
                const pass_io_builder& declared = m_entries[i].declared;
                bool writes = false;
                bool reads = false;
                for (const resource_use& use : declared.uses())
                {
                    if (use.name == resource)
                    {
                        (use.access == resource_access::write ? writes : reads) = true;
                    }
                }
                if (writes && !reads)
                {
                    return m_entries[i].instance->name();
                }
            }
            return nullptr;
        };

        std::unordered_set<std::string> produced(m_external.begin(), m_external.end());
        bool hazard_free = true;
        std::string order;
        for (size_t i = 0; i < m_entries.size(); ++i)
        {
            const entry& e = m_entries[i];
            const char* name = e.instance->name();
            for (const resource_use& use : e.declared.uses())
            {
                if (produced.find(use.name) != produced.end())
                {
                    continue;
                }
                if (use.access == resource_access::read)
                {
                    LOG_ERR(
                        "pass_list: pass '%s' reads resource '%s' before any pass produces it", name, use.name.c_str());
                    hazard_free = false;
                }
                else if (use.access == resource_access::read_optional)
                {
                    if (const char* producer = produced_later(i, use.name); producer != nullptr)
                    {
                        LOG_ERR("pass_list: pass '%s' reads resource '%s', which pass '%s' only produces after it",
                                name,
                                use.name.c_str(),
                                producer);
                        hazard_free = false;
                    }
                }
            }
            for (const resource_use& use : e.declared.uses())
            {
                if (use.access == resource_access::write)
                {
                    produced.insert(use.name);
                }
            }
            if (!order.empty())
            {
                order += ", ";
            }
            order += name;
            if (!e.enabled)
            {
                order += " (disabled)";
            }
        }
        LOG_INF("pass_list: validated %zu passes (%s): %s",
                m_entries.size(),
                hazard_free ? "no hazards" : "hazards found — see errors",
                order.c_str());
        return hazard_free;
    }

    pass* pass_list::find(std::string_view name) const
    {
        const size_t index = index_of(name);
        return index < m_entries.size() ? m_entries[index].instance.get() : nullptr;
    }

    void pass_list::prepare(const frame_context& ctx)
    {
        prepare_range(ctx, 0, m_entries.size());
    }

    void pass_list::prepare_range(const frame_context& ctx, size_t first, size_t last)
    {
        compile_if_changed();
        std::vector<gpu::texture> textures;
        // The textures of @p e's declarations of @p access kind with a GPU
        // state, as the store holds them now.
        const auto resolve = [&](entry& e, bool writes)
        {
            if (ctx.resources == nullptr)
            {
                return;
            }
            for (const resource_use& use : e.declared.uses())
            {
                if (use.textures == nullptr || use.state == gpu::resource_state::undefined ||
                    (use.access == resource_access::write) != writes)
                {
                    continue;
                }
                textures.clear();
                use.textures(*ctx.resources, use.name, textures);
                for (const gpu::texture tex : textures)
                {
                    e.entry_states.push_back({tex, use.state});
                }
            }
        };
        for (size_t i = first; i < last && i < m_entries.size(); ++i)
        {
            entry& e = m_entries[i];
            e.entry_states.clear();
            if (!m_graph.runs[i])
            {
                continue;
            }
            PROFILE_SCOPE(e.zone_name);
            const declared_access_scope access{ctx.resources, e.instance->name(), e.declared};
            resolve(e, false);
            e.instance->prepare(ctx);
            resolve(e, true);
        }
    }

    void pass_list::record(gpu::command_encoder& encoder, const frame_context& ctx, pass_hooks* hooks) const
    {
        record_range(encoder, ctx, hooks, 0, m_entries.size());
    }

    size_t pass_list::first_index_of(render_stage stage) const noexcept
    {
        for (size_t i = 0; i < m_entries.size(); ++i)
        {
            if (m_entries[i].stage >= stage)
            {
                return i;
            }
        }
        return m_entries.size();
    }

    void pass_list::record_range(
        gpu::command_encoder& encoder, const frame_context& ctx, pass_hooks* hooks, size_t first, size_t last) const
    {
        for (size_t i = first; i < last && i < m_entries.size(); ++i)
        {
            const entry& e = m_entries[i];
            pass& p = *e.instance;
            const char* name = p.name();
            const bool async = m_async_compute && std::any_of(m_graph.async_passes.begin(),
                                                              m_graph.async_passes.end(),
                                                              [i](const graph_async_pass& a) { return a.pass == i; });
            if (i >= m_graph.runs.size() || !m_graph.runs[i] || async)
            {
                // Disabled, culled or recorded on the async compute queue:
                // nothing recorded here, but the hooks still bracket the
                // slot so their per-index state stays aligned with the list.
                if (hooks != nullptr)
                {
                    hooks->before_pass(encoder, i, name);
                    hooks->after_pass(encoder, i, name);
                }
                continue;
            }
            // DIAGNOSTIC
            static const bool diag_sync = std::getenv("ALPHAENGINE_DIAG_SYNC_PASSES") != nullptr;
            if (diag_sync)
            {
                LOG_WRN("diag: recording pass %zu '%s'", i, name);
            }
            // The debug group names the pass in a graphics debugger's
            // command tree; the hooks (the GPU profiler) bracket it.
            encoder.push_debug_group(name);
            if (hooks != nullptr)
            {
                hooks->before_pass(encoder, i, name);
            }
            {
                PROFILE_SCOPE(e.zone_name);
                const declared_access_scope access{ctx.resources, name, e.declared};
                encoder.enter_states(e.entry_states);
                p.record(encoder, ctx);
            }
            if (hooks != nullptr)
            {
                hooks->after_pass(encoder, i, name);
            }
            encoder.pop_debug_group();
        }
    }

    void pass_list::record_async(gpu::command_encoder& encoder, const frame_context& ctx, size_t index) const
    {
        if (index >= m_entries.size())
        {
            return;
        }
        const entry& e = m_entries[index];
        pass& p = *e.instance;
        encoder.push_debug_group(p.name());
        {
            PROFILE_SCOPE(e.zone_name);
            const declared_access_scope access{ctx.resources, p.name(), e.declared};
            encoder.enter_states(e.entry_states);
            p.record(encoder, ctx);
        }
        encoder.pop_debug_group();
    }

    void pass_list::resize(uint32_t width, uint32_t height) const
    {
        for (const entry& e : m_entries)
        {
            e.instance->resize(width, height);
        }
    }

    std::vector<std::string> pass_list::pass_names() const
    {
        std::vector<std::string> names;
        names.reserve(m_entries.size());
        for (const entry& e : m_entries)
        {
            names.emplace_back(e.instance->name());
        }
        return names;
    }

    void pass_list::clear()
    {
        m_entries.clear();
        m_external.clear();
        m_graph = {};
        m_graph_dirty = true;
        m_logged_culled.clear();
        m_logged_async.clear();
    }
} // namespace rendering_engine
