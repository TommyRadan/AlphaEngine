// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/cluster_page_residency.hpp>

#include <algorithm>

namespace rendering_engine
{
    cluster_mesh_id cluster_page_residency::add_mesh(const assets::cluster_paging& paging)
    {
        auto id = static_cast<cluster_mesh_id>(m_meshes.size());
        for (cluster_mesh_id at = 0; at < m_meshes.size(); ++at)
        {
            if (!m_meshes[at].live)
            {
                id = at;
                break;
            }
        }
        if (id == m_meshes.size())
        {
            m_meshes.emplace_back();
        }
        mesh_entry& mesh = m_meshes[id];
        mesh.live = true;
        mesh.pages.clear();
        mesh.pages.reserve(paging.pages.size());
        for (const assets::cluster_page& page : paging.pages)
        {
            page_entry& entry = mesh.pages.emplace_back();
            entry.size = page.size;
            entry.dependencies = page.dependencies;
            entry.root = page.dependencies.empty();
        }
        return id;
    }

    void cluster_page_residency::remove_mesh(cluster_mesh_id mesh)
    {
        if (mesh >= m_meshes.size() || !m_meshes[mesh].live)
        {
            return;
        }
        for (const page_entry& page : m_meshes[mesh].pages)
        {
            if (page.state != cluster_page_state::absent)
            {
                m_used -= page.size;
            }
            if (page.state == cluster_page_state::loading)
            {
                --m_loading;
            }
        }
        m_meshes[mesh] = mesh_entry{};
        std::erase_if(m_asked, [mesh](const cluster_page_ref& page) { return page.mesh == mesh; });
    }

    cluster_page_residency::page_entry* cluster_page_residency::find(cluster_page_ref page) noexcept
    {
        if (page.mesh >= m_meshes.size() || !m_meshes[page.mesh].live || page.page >= m_meshes[page.mesh].pages.size())
        {
            return nullptr;
        }
        return &m_meshes[page.mesh].pages[page.page];
    }

    cluster_page_state cluster_page_residency::state(cluster_mesh_id mesh, std::uint32_t page) const noexcept
    {
        if (mesh >= m_meshes.size() || !m_meshes[mesh].live || page >= m_meshes[mesh].pages.size())
        {
            return cluster_page_state::absent;
        }
        return m_meshes[mesh].pages[page].state;
    }

    void cluster_page_residency::request(cluster_mesh_id mesh, std::uint32_t page, float priority)
    {
        ask(mesh, page, priority);
    }

    void cluster_page_residency::ask(cluster_mesh_id mesh, std::uint32_t page, float priority)
    {
        page_entry* entry = find({mesh, page});
        if (entry == nullptr)
        {
            return;
        }
        if (entry->asked == m_frame)
        {
            if (priority <= entry->priority)
            {
                return;
            }
        }
        else
        {
            entry->asked = m_frame;
            m_asked.push_back({mesh, page});
        }
        entry->priority = priority;
        // A page's dependencies are wanted at least as much as it is.
        const std::vector<std::uint32_t> dependencies = entry->dependencies;
        for (const std::uint32_t dependency : dependencies)
        {
            ask(mesh, dependency, priority);
        }
    }

    void cluster_page_residency::hold(cluster_page_ref page, cluster_page_state state)
    {
        page_entry& entry = *find(page);
        entry.state = state;
        m_used += entry.size;
        for (const std::uint32_t dependency : entry.dependencies)
        {
            ++m_meshes[page.mesh].pages[dependency].dependents;
        }
    }

    void cluster_page_residency::drop(cluster_page_ref page)
    {
        page_entry& entry = *find(page);
        if (entry.state == cluster_page_state::loading)
        {
            --m_loading;
        }
        entry.state = cluster_page_state::absent;
        m_used -= entry.size;
        for (const std::uint32_t dependency : entry.dependencies)
        {
            --m_meshes[page.mesh].pages[dependency].dependents;
        }
    }

    cluster_page_plan cluster_page_residency::update()
    {
        cluster_page_plan plan;
        // The root pages are always asked for, above everything else.
        for (cluster_mesh_id mesh = 0; mesh < m_meshes.size(); ++mesh)
        {
            if (!m_meshes[mesh].live)
            {
                continue;
            }
            for (std::uint32_t page = 0; page < m_meshes[mesh].pages.size(); ++page)
            {
                if (m_meshes[mesh].pages[page].root)
                {
                    ask(mesh, page, std::numeric_limits<float>::infinity());
                }
            }
        }

        // What this frame asks for is used; of it, what is not held and can
        // load (its dependencies held), most wanted first.
        std::vector<cluster_page_ref> wanted;
        std::uint32_t missing = 0;
        for (const cluster_page_ref& page : m_asked)
        {
            page_entry& entry = *find(page);
            entry.last_used = m_frame;
            if (entry.state != cluster_page_state::absent)
            {
                continue;
            }
            ++missing;
            const bool ready =
                std::all_of(entry.dependencies.begin(),
                            entry.dependencies.end(),
                            [&](std::uint32_t dependency)
                            { return m_meshes[page.mesh].pages[dependency].state == cluster_page_state::resident; });
            if (ready)
            {
                wanted.push_back(page);
            }
        }
        std::stable_sort(wanted.begin(),
                         wanted.end(),
                         [&](const cluster_page_ref& a, const cluster_page_ref& b)
                         { return find(a)->priority > find(b)->priority; });

        // The pages that can go: held, not roots, not used this frame, and
        // with no held page depending on them; the least recently used
        // first, the finest (the last of its mesh) first among equals.
        std::vector<cluster_page_ref> victims;
        const auto gather_victims = [&]()
        {
            victims.clear();
            for (cluster_mesh_id mesh = 0; mesh < m_meshes.size(); ++mesh)
            {
                for (std::uint32_t page = 0; page < m_meshes[mesh].pages.size(); ++page)
                {
                    const page_entry& entry = m_meshes[mesh].pages[page];
                    if (entry.state == cluster_page_state::resident && !entry.root && entry.dependents == 0 &&
                        entry.last_used < m_frame)
                    {
                        victims.push_back({mesh, page});
                    }
                }
            }
            std::sort(victims.begin(),
                      victims.end(),
                      [&](const cluster_page_ref& a, const cluster_page_ref& b)
                      {
                          const std::uint64_t used_a = find(a)->last_used;
                          const std::uint64_t used_b = find(b)->last_used;
                          return used_a != used_b ? used_a < used_b : a.page > b.page;
                      });
            // Taken from the back.
            std::reverse(victims.begin(), victims.end());
        };
        // Evicts until @p needed more bytes fit; false when nothing more can go.
        const auto make_room = [&](std::uint64_t needed)
        {
            while (m_used + needed > m_budget)
            {
                if (victims.empty())
                {
                    gather_victims();
                    if (victims.empty())
                    {
                        return false;
                    }
                }
                const cluster_page_ref victim = victims.back();
                victims.pop_back();
                const page_entry& entry = *find(victim);
                if (entry.state != cluster_page_state::resident || entry.dependents != 0)
                {
                    continue;
                }
                drop(victim);
                plan.evictions.push_back(victim);
            }
            return true;
        };

        make_room(0);
        for (const cluster_page_ref& page : wanted)
        {
            if (m_loading >= m_max_loading)
            {
                break;
            }
            const page_entry& entry = *find(page);
            if (!entry.root && !make_room(entry.size))
            {
                break;
            }
            hold(page, cluster_page_state::loading);
            ++m_loading;
            plan.loads.push_back(page);
        }

        m_stats = {};
        m_stats.budget_bytes = m_budget;
        m_stats.missing_pages = missing;
        for (const mesh_entry& mesh : m_meshes)
        {
            for (const page_entry& entry : mesh.pages)
            {
                if (entry.state == cluster_page_state::resident)
                {
                    m_stats.resident_bytes += entry.size;
                    ++m_stats.resident_pages;
                }
                else if (entry.state == cluster_page_state::loading)
                {
                    m_stats.loading_bytes += entry.size;
                    ++m_stats.loading_pages;
                }
            }
        }
        m_asked.clear();
        ++m_frame;
        return plan;
    }

    bool cluster_page_residency::adopt(cluster_page_ref page)
    {
        const page_entry* entry = find(page);
        if (entry == nullptr || entry->state != cluster_page_state::absent)
        {
            return false;
        }
        for (const std::uint32_t dependency : entry->dependencies)
        {
            if (m_meshes[page.mesh].pages[dependency].state != cluster_page_state::resident)
            {
                return false;
            }
        }
        hold(page, cluster_page_state::resident);
        return true;
    }

    void cluster_page_residency::loaded(cluster_page_ref page)
    {
        page_entry* entry = find(page);
        if (entry != nullptr && entry->state == cluster_page_state::loading)
        {
            entry->state = cluster_page_state::resident;
            --m_loading;
        }
    }

    void cluster_page_residency::failed(cluster_page_ref page)
    {
        page_entry* entry = find(page);
        if (entry != nullptr && entry->state == cluster_page_state::loading)
        {
            drop(page);
        }
    }

    void write_cluster_group_table(const assets::cluster_paging& paging,
                                   const cluster_page_residency& residency,
                                   cluster_mesh_id mesh,
                                   std::span<const std::uint32_t> page_base,
                                   std::vector<std::uint32_t>& out)
    {
        out.resize(paging.groups.size());
        for (std::size_t g = 0; g < paging.groups.size(); ++g)
        {
            const std::uint32_t page = paging.groups[g].page;
            out[g] =
                page < page_base.size() && residency.is_resident(mesh, page) ? page_base[page] : cluster_group_absent;
        }
    }

    cluster_residency cluster_residency_of(const assets::cluster_paging& paging,
                                           const cluster_page_residency& residency,
                                           cluster_mesh_id mesh,
                                           std::uint32_t cluster)
    {
        cluster_residency held;
        if (cluster >= paging.group.size())
        {
            return held;
        }
        held.present = residency.is_resident(mesh, paging.groups[paging.group[cluster]].page);
        const std::uint32_t source = paging.source[cluster];
        held.source_absent =
            source != assets::no_cluster_group && !residency.is_resident(mesh, paging.groups[source].page);
        return held;
    }
} // namespace rendering_engine
