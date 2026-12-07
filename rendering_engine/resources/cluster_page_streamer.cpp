// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/cluster_page_streamer.hpp>

#include <core/log.hpp>
#include <core/os/os.hpp>

namespace rendering_engine
{
    cluster_page_streamer::~cluster_page_streamer()
    {
        quit();
    }

    void cluster_page_streamer::init(core::async_io* io,
                                     std::uint64_t budget_bytes,
                                     std::uint32_t max_loading,
                                     upload_step upload,
                                     release_step release)
    {
        quit();
        m_io = io;
        m_upload = std::move(upload);
        m_release = std::move(release);
        m_residency = cluster_page_residency{budget_bytes, max_loading};
        m_stats = {};
    }

    void cluster_page_streamer::quit()
    {
        for (cluster_mesh_id mesh = 0; mesh < m_meshes.size(); ++mesh)
        {
            remove_mesh(mesh);
        }
        m_meshes.clear();
        m_io = nullptr;
    }

    cluster_mesh_id cluster_page_streamer::add_mesh(std::shared_ptr<const assets::cluster_paging> paging,
                                                    cluster_page_source source)
    {
        const cluster_mesh_id id = m_residency.add_mesh(*paging);
        if (id >= m_meshes.size())
        {
            m_meshes.resize(id + 1);
        }
        mesh_entry& mesh = m_meshes[id];
        mesh.bases.assign(paging->pages.size(), cluster_group_absent);
        mesh.reads.assign(paging->pages.size(), core::io_ticket{});
        mesh.source = std::move(source);
        mesh.paging = std::move(paging);
        return id;
    }

    bool cluster_page_streamer::adopt(cluster_mesh_id mesh, std::uint32_t page, std::uint32_t base)
    {
        if (mesh >= m_meshes.size() || page >= m_meshes[mesh].bases.size() || !m_residency.adopt({mesh, page}))
        {
            return false;
        }
        m_meshes[mesh].bases[page] = base;
        return true;
    }

    void cluster_page_streamer::remove_mesh(cluster_mesh_id mesh)
    {
        if (mesh >= m_meshes.size() || m_meshes[mesh].paging == nullptr)
        {
            return;
        }
        mesh_entry& entry = m_meshes[mesh];
        for (std::uint32_t page = 0; page < entry.reads.size(); ++page)
        {
            core::io_ticket& read = entry.reads[page];
            if (read.valid() && !read.cancel())
            {
                // Running: its bytes arrive for a mesh that is gone.
                read.wait();
            }
            if (m_residency.is_resident(mesh, page) && m_release)
            {
                m_release({mesh, page});
            }
        }
        m_residency.remove_mesh(mesh);
        entry = mesh_entry{};
    }

    void cluster_page_streamer::finish(cluster_page_ref ref, std::span<const std::byte> payload)
    {
        mesh_entry& mesh = m_meshes[ref.mesh];
        const assets::cluster_page& page = mesh.paging->pages[ref.page];
        const std::optional<std::uint32_t> base =
            payload.size() == page.size && m_upload ? m_upload(ref, page, payload) : std::nullopt;
        if (!base)
        {
            m_residency.failed(ref);
            return;
        }
        mesh.bases[ref.page] = *base;
        m_residency.loaded(ref);
        ++m_stats.uploaded_pages;
    }

    void cluster_page_streamer::update()
    {
        m_stats.uploaded_pages = 0;
        m_stats.released_pages = 0;
        m_stats.pending_reads = 0;

        // The reads that finished.
        for (cluster_mesh_id id = 0; id < m_meshes.size(); ++id)
        {
            mesh_entry& mesh = m_meshes[id];
            for (std::uint32_t page = 0; page < mesh.reads.size(); ++page)
            {
                core::io_ticket& read = mesh.reads[page];
                if (!read.valid())
                {
                    continue;
                }
                if (!read.ready())
                {
                    ++m_stats.pending_reads;
                    continue;
                }
                if (read.status() == core::io_status::done)
                {
                    const std::vector<std::byte> bytes = read.take_bytes();
                    m_stats.read_bytes_total += bytes.size();
                    finish({id, page}, bytes);
                }
                else
                {
                    LOG_WRN("cluster page %u of %s could not be read: %s",
                            page,
                            core::os::path_to_utf8(mesh.source.file).c_str(),
                            read.error().c_str());
                    m_residency.failed({id, page});
                }
                read = core::io_ticket{};
            }
        }

        const cluster_page_plan plan = m_residency.update();
        for (const cluster_page_ref& ref : plan.evictions)
        {
            m_meshes[ref.mesh].bases[ref.page] = cluster_group_absent;
            if (m_release)
            {
                m_release(ref);
            }
            ++m_stats.released_pages;
        }
        int priority = static_cast<int>(plan.loads.size());
        for (const cluster_page_ref& ref : plan.loads)
        {
            mesh_entry& mesh = m_meshes[ref.mesh];
            const assets::cluster_page& page = mesh.paging->pages[ref.page];
            if (mesh.source.file.empty())
            {
                finish(ref, page.bytes);
                continue;
            }
            if (m_io == nullptr)
            {
                m_residency.failed(ref);
                continue;
            }
            // Earlier in the plan is wanted more.
            mesh.reads[ref.page] = m_io->read({.path = mesh.source.file,
                                               .offset = mesh.source.section + page.offset,
                                               .size = page.size,
                                               .priority = priority--});
            ++m_stats.pending_reads;
        }
        m_stats.residency = m_residency.stats();
    }

    std::span<const std::uint32_t> cluster_page_streamer::page_bases(cluster_mesh_id mesh) const noexcept
    {
        if (mesh >= m_meshes.size())
        {
            return {};
        }
        return m_meshes[mesh].bases;
    }

    void cluster_page_streamer::write_group_table(cluster_mesh_id mesh, std::vector<std::uint32_t>& out) const
    {
        if (mesh >= m_meshes.size() || m_meshes[mesh].paging == nullptr)
        {
            out.clear();
            return;
        }
        write_cluster_group_table(*m_meshes[mesh].paging, m_residency, mesh, m_meshes[mesh].bases, out);
    }
} // namespace rendering_engine
