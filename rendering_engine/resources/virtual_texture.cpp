// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "vt"

#include <rendering_engine/resources/virtual_texture.hpp>

#include <algorithm>
#include <exception>
#include <utility>

#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/resources/texture_asset.hpp>

namespace rendering_engine
{
    virtual_texture::~virtual_texture()
    {
        if (m_system != nullptr)
        {
            m_system->release(*this);
        }
    }

    core::math::vec4 virtual_texture::layout_vector() const noexcept
    {
        return {m_layout.uv_scale_u(),
                m_layout.uv_scale_v(),
                static_cast<float>(m_layout.pages_across(0)),
                static_cast<float>(m_layout.level_count)};
    }

    core::math::vec4 virtual_texture::pages_vector() const noexcept
    {
        const float atlas_texels = m_atlas != nullptr ? static_cast<float>(m_atlas->width) : 1.0f;
        return {static_cast<float>(m_layout.page_size),
                static_cast<float>(m_layout.border),
                1.0f / atlas_texels,
                m_layout.space == assets::color_space::srgb ? 1.0f : 0.0f};
    }

    bool virtual_texture::bind(material& mat,
                               std::string_view table_slot,
                               std::string_view atlas_slot,
                               std::string_view layout_param,
                               std::string_view pages_param) const
    {
        if (m_system == nullptr || m_page_table == nullptr || m_atlas == nullptr)
        {
            return false;
        }
        bool bound = mat.set_texture(table_slot, m_page_table);
        bound = mat.set_texture(atlas_slot, m_atlas) && bound;
        bound = mat.set_vector(layout_param, layout_vector()) && bound;
        bound = mat.set_vector(pages_param, pages_vector()) && bound;
        return bound;
    }

    virtual_texture_system::~virtual_texture_system()
    {
        quit();
    }

    void
    virtual_texture_system::init(gpu::device& device, core::async_io* io, const virtual_texturing_settings& settings)
    {
        m_device = &device;
        m_io = io;
        m_settings = settings;
        m_settings.atlas_pages = std::clamp(m_settings.atlas_pages, 2u, virtual_texturing_settings::max_atlas_pages);
        m_residency.init(m_settings.atlas_pages);
        m_stats = {};
    }

    void virtual_texture_system::quit()
    {
        for (pending_read& read : m_reads)
        {
            if (!read.ticket.cancel())
            {
                read.ticket.wait();
            }
        }
        m_reads.clear();
        // A page still being generated finishes on its own: the job holds
        // its state and its copy of the generator.
        m_generating.clear();
        m_arrived.clear();
        for (source& entry : m_sources)
        {
            if (entry.texture != nullptr)
            {
                entry.texture->m_system = nullptr;
                entry.texture->m_id.reset();
                entry.texture = nullptr;
            }
        }
        m_sources.clear();
        m_atlas.reset();
        m_atlas_stride = 0;
        m_device = nullptr;
        m_io = nullptr;
    }

    bool virtual_texture_system::ensure_atlas(const assets::virtual_texture_layout& layout, const std::string& label)
    {
        if (m_atlas != nullptr)
        {
            if (layout.page_stride() != m_atlas_stride)
            {
                LOG_ERR("virtual texture '%s': pages of %u texels with their border do not fit the atlas's %u",
                        label.c_str(),
                        layout.page_stride(),
                        m_atlas_stride);
                return false;
            }
            return true;
        }
        const std::uint32_t texels = layout.page_stride() * m_residency.slots_across();
        if (texels > m_device->limits().max_texture_size_2d)
        {
            LOG_ERR("virtual texture atlas of %u texels is larger than the device's %u; lower atlas_pages",
                    texels,
                    m_device->limits().max_texture_size_2d);
            return false;
        }
        gpu::texture_descriptor descriptor{};
        descriptor.format = gpu::texture_format::rgba8_unorm;
        descriptor.width = texels;
        descriptor.height = texels;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_copy_dst;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        const gpu::texture texture = m_device->create_texture(descriptor);
        if (!texture.valid())
        {
            LOG_ERR("virtual texture atlas of %u texels could not be created", texels);
            return false;
        }
        m_device->set_debug_name(texture, "virtual texture atlas");
        auto asset = std::make_shared<texture_asset>(*m_device);
        asset->texture = texture;
        asset->format = descriptor.format;
        asset->width = texels;
        asset->height = texels;
        m_atlas = std::move(asset);
        m_atlas_stride = layout.page_stride();
        LOG_INF("virtual texture atlas: %u pages square of %u texels (%u texels across)",
                m_residency.slots_across(),
                m_atlas_stride,
                texels);
        return true;
    }

    std::shared_ptr<virtual_texture>
    virtual_texture_system::adopt(const assets::virtual_texture_layout& layout, source origin, const std::string& label)
    {
        if (!enabled())
        {
            return nullptr;
        }
        if (layout.pages_across(0) > max_virtual_slots_across * 16 || layout.level_count > 16)
        {
            LOG_ERR("virtual texture '%s' has more pages than a feedback texel names", label.c_str());
            return nullptr;
        }
        if (!ensure_atlas(layout, label))
        {
            return nullptr;
        }
        const std::optional<std::uint32_t> id = m_residency.add_texture(layout);
        if (!id.has_value())
        {
            LOG_ERR("virtual texture '%s': already %u virtual textures, the most the feedback tells apart",
                    label.c_str(),
                    max_virtual_textures);
            return nullptr;
        }

        gpu::texture_descriptor descriptor{};
        descriptor.format = gpu::texture_format::rgba8_unorm;
        descriptor.width = layout.pages_across(0);
        descriptor.height = layout.pages_across(0);
        descriptor.mip_level_count = layout.level_count;
        descriptor.mipmaps = layout.level_count > 1;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_copy_dst;
        descriptor.min_filter = gpu::filter_mode::nearest;
        descriptor.mag_filter = gpu::filter_mode::nearest;
        descriptor.mipmap_filter = gpu::mipmap_mode::nearest;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        const gpu::texture table = m_device->create_texture(descriptor);
        if (!table.valid())
        {
            m_residency.remove_texture(*id);
            LOG_ERR("virtual texture '%s': its page table could not be created", label.c_str());
            return nullptr;
        }
        m_device->set_debug_name(table, "virtual texture page table");

        std::shared_ptr<virtual_texture> texture{new virtual_texture{}};
        texture->m_system = this;
        texture->m_id = id;
        texture->m_layout = layout;
        texture->m_label = label;
        texture->m_atlas = m_atlas;
        auto table_asset = std::make_shared<texture_asset>(*m_device);
        table_asset->texture = table;
        table_asset->format = descriptor.format;
        table_asset->width = descriptor.width;
        table_asset->height = descriptor.height;
        texture->m_page_table = std::move(table_asset);

        if (m_sources.size() <= *id)
        {
            m_sources.resize(*id + 1);
        }
        origin.texture = texture.get();
        m_sources[*id] = std::move(origin);
        LOG_DBG("virtual texture '%s': %ux%u, %u levels of pages of %u texels",
                label.c_str(),
                layout.width,
                layout.height,
                layout.level_count,
                layout.page_size);
        // The whole table starts dirty: it is uploaded, all empty, before
        // the first page lands.
        upload_page_tables();
        return texture;
    }

    void virtual_texture_system::release(virtual_texture& texture)
    {
        if (!texture.m_id.has_value())
        {
            return;
        }
        const std::uint32_t id = *texture.m_id;
        std::erase_if(m_reads,
                      [id](pending_read& read)
                      {
                          if (read.page.texture != id)
                          {
                              return false;
                          }
                          if (!read.ticket.cancel())
                          {
                              read.ticket.wait();
                          }
                          return true;
                      });
        std::erase_if(m_arrived, [id](const arrived_page& page) { return page.page.texture == id; });
        std::erase_if(m_generating,
                      [id](const std::shared_ptr<generated_page>& page) { return page->page.texture == id; });
        m_residency.remove_texture(id);
        if (id < m_sources.size())
        {
            m_sources[id] = source{};
        }
        texture.m_id.reset();
        texture.m_system = nullptr;
    }

    std::shared_ptr<virtual_texture> virtual_texture_system::open_file(const std::filesystem::path& file,
                                                                       const std::string& label)
    {
        if (!enabled())
        {
            return nullptr;
        }
        std::vector<std::byte> header;
        std::string error;
        if (!core::default_vfs().read_file_range(file, 0, assets::virtual_texture_header_size, header, &error))
        {
            LOG_ERR("virtual texture '%s': could not read its header: %s", label.c_str(), error.c_str());
            return nullptr;
        }
        const std::optional<assets::virtual_texture_layout> layout =
            assets::read_virtual_texture_layout(header.data(), header.size());
        if (!layout.has_value())
        {
            LOG_ERR("virtual texture '%s': not a virtual texture file", label.c_str());
            return nullptr;
        }
        const std::optional<std::uint64_t> size = core::default_vfs().file_size(file);
        if (!size.has_value() || *size < layout->file_size())
        {
            LOG_ERR("virtual texture '%s': the file is shorter than its pages", label.c_str());
            return nullptr;
        }
        source origin;
        origin.file = file;
        return adopt(*layout, std::move(origin), label);
    }

    std::shared_ptr<virtual_texture> virtual_texture_system::create(const assets::virtual_texture_layout& layout,
                                                                    virtual_page_generator generator,
                                                                    const std::string& label)
    {
        if (!generator)
        {
            return nullptr;
        }
        source origin;
        origin.generator = std::move(generator);
        return adopt(layout, std::move(origin), label);
    }

    std::shared_ptr<virtual_texture> virtual_texture_system::create_from_image(const assets::image& image,
                                                                               assets::color_space space,
                                                                               std::uint32_t page_size,
                                                                               std::uint32_t border,
                                                                               const std::string& label)
    {
        if (!enabled())
        {
            return nullptr;
        }
        const std::optional<assets::virtual_texture_layout> layout =
            assets::plan_virtual_texture(image.get_width(), image.get_height(), page_size, border, space);
        if (!layout.has_value())
        {
            LOG_ERR("virtual texture '%s' cannot be cut into pages of %u texels", label.c_str(), page_size);
            return nullptr;
        }
        auto levels = std::make_shared<std::vector<assets::image>>(assets::virtual_texture_levels(image, *layout));
        const assets::virtual_texture_layout shape = *layout;
        return create(
            shape,
            [levels, shape](const assets::virtual_page& page, std::span<std::byte> out) {
                return page.level < levels->size() &&
                       assets::extract_virtual_page((*levels)[page.level], shape, page, out);
            },
            label);
    }

    const virtual_texture* virtual_texture_system::find(const texture_asset* table) const noexcept
    {
        if (table == nullptr)
        {
            return nullptr;
        }
        for (const source& entry : m_sources)
        {
            if (entry.texture != nullptr && entry.texture->m_page_table.get() == table)
            {
                return entry.texture;
            }
        }
        return nullptr;
    }

    const virtual_texture* virtual_texture_system::find(const material& mat) const
    {
        if (!any())
        {
            return nullptr;
        }
        std::vector<const texture_asset*> textures;
        mat.collect_texture_assets(textures);
        for (const texture_asset* texture : textures)
        {
            if (const virtual_texture* found = find(texture))
            {
                return found;
            }
        }
        return nullptr;
    }

    bool virtual_texture_system::any() const noexcept
    {
        return std::any_of(m_sources.begin(), m_sources.end(), [](const source& s) { return s.texture != nullptr; });
    }

    void virtual_texture_system::update(std::span<const std::uint32_t> feedback, std::uint64_t frame)
    {
        if (m_device == nullptr || !any())
        {
            return;
        }
        PROFILE_SCOPE("virtual texturing");

        // The reads that finished become arrivals.
        std::erase_if(m_reads,
                      [this](pending_read& read)
                      {
                          if (!read.ticket.ready())
                          {
                              return false;
                          }
                          std::vector<std::byte> bytes = read.ticket.take_bytes();
                          const assets::virtual_texture_layout& layout = m_residency.layout(read.page.texture);
                          if (bytes.size() != layout.page_bytes())
                          {
                              LOG_WRN("virtual texture page %u/%u,%u of '%s' could not be read: %s",
                                      read.page.page.level,
                                      read.page.page.x,
                                      read.page.page.y,
                                      m_sources[read.page.texture].texture->label().c_str(),
                                      read.ticket.error().c_str());
                              m_residency.cancel_pending(read.page);
                              return true;
                          }
                          m_stats.read_bytes_total += bytes.size();
                          m_arrived.push_back({read.page, std::move(bytes)});
                          return true;
                      });

        // The pages generated on the job pool that are done arrive too.
        std::erase_if(m_generating,
                      [this](const std::shared_ptr<generated_page>& page)
                      {
                          if (!page->done.load(std::memory_order_acquire))
                          {
                              return false;
                          }
                          if (page->ok)
                          {
                              m_arrived.push_back({page->page, std::move(page->bytes)});
                          }
                          else
                          {
                              m_residency.cancel_pending(page->page);
                          }
                          return true;
                      });

        // Decide the next reads from the feedback, which first marks the
        // pages this frame uses, so the uploads below never evict them.
        collect_virtual_requests(feedback, m_demands);
        m_stats.requested_pages = m_demands.size();
        const std::size_t in_flight = m_reads.size() + m_generating.size() + m_arrived.size();
        const std::size_t room =
            in_flight < m_settings.max_pending_reads ? m_settings.max_pending_reads - in_flight : 0;
        m_residency.request(m_demands, frame, room, m_loads);
        for (const virtual_page_request& load : m_loads)
        {
            source& origin = m_sources[load.texture];
            const assets::virtual_texture_layout& layout = m_residency.layout(load.texture);
            m_residency.mark_pending(load);
            if (origin.generator && m_jobs != nullptr)
            {
                auto page = std::make_shared<generated_page>();
                page->page = load;
                page->bytes.resize(layout.page_bytes());
                m_generating.push_back(page);
                m_jobs->dispatch(
                    [page, generator = origin.generator]
                    {
                        try
                        {
                            page->ok = generator(page->page.page, page->bytes);
                        }
                        catch (const std::exception& error)
                        {
                            LOG_ERR("virtual texture page could not be generated: %s", error.what());
                            page->ok = false;
                        }
                        page->done.store(true, std::memory_order_release);
                    });
                continue;
            }
            if (origin.generator)
            {
                std::vector<std::byte> bytes(layout.page_bytes());
                if (origin.generator(load.page, bytes))
                {
                    m_arrived.push_back({load, std::move(bytes)});
                }
                else
                {
                    m_residency.cancel_pending(load);
                }
                continue;
            }
            core::io_request request;
            request.path = origin.file;
            request.offset = layout.page_offset(load.page);
            request.size = layout.page_bytes();
            request.priority = static_cast<int>(load.page.level);
            if (m_io != nullptr)
            {
                m_reads.push_back({load, m_io->read(std::move(request))});
                continue;
            }
            std::vector<std::byte> bytes;
            if (core::default_vfs().read_file_range(request.path, request.offset, *request.size, bytes))
            {
                m_stats.read_bytes_total += bytes.size();
                m_arrived.push_back({load, std::move(bytes)});
            }
            else
            {
                m_residency.cancel_pending(load);
            }
        }

        // Upload what arrived, within the frame's allowance, coarser pages first.
        std::stable_sort(m_arrived.begin(),
                         m_arrived.end(),
                         [](const arrived_page& a, const arrived_page& b)
                         { return a.page.page.level > b.page.page.level; });
        const std::size_t uploads = std::min<std::size_t>(m_arrived.size(), std::max(m_settings.uploads_per_frame, 1u));
        for (std::size_t i = 0; i < uploads; ++i)
        {
            const arrived_page& page = m_arrived[i];
            const std::optional<virtual_texture_residency::placement> placed = m_residency.place(page.page, frame);
            if (!placed.has_value())
            {
                m_residency.cancel_pending(page.page);
                continue;
            }
            gpu::texture_write_region region{};
            region.x = (placed->slot % m_residency.slots_across()) * m_atlas_stride;
            region.y = (placed->slot / m_residency.slots_across()) * m_atlas_stride;
            region.width = m_atlas_stride;
            region.height = m_atlas_stride;
            if (!m_device->write_texture_region(m_atlas->texture, region, page.bytes.data(), page.bytes.size()))
            {
                LOG_WRN("virtual texture page could not be uploaded into the atlas");
            }
        }
        m_arrived.erase(m_arrived.begin(), m_arrived.begin() + static_cast<std::ptrdiff_t>(uploads));
        m_stats.uploaded_pages = uploads;

        upload_page_tables();
        m_stats.residency = m_residency.stats();
    }

    void virtual_texture_system::upload_page_tables()
    {
        for (std::uint32_t id = 0; id < m_sources.size(); ++id)
        {
            const virtual_texture* texture = m_sources[id].texture;
            if (texture == nullptr)
            {
                continue;
            }
            const assets::virtual_texture_layout& layout = texture->layout();
            bool dirty = false;
            for (std::uint32_t level = 0; level < layout.level_count; ++level)
            {
                const virtual_page_rect rect = m_residency.dirty_rect(id, level);
                if (rect.empty())
                {
                    continue;
                }
                dirty = true;
                const std::span<const std::uint32_t> table = m_residency.page_table(id, level);
                const std::uint32_t across = layout.pages_across(level);
                const std::uint32_t width = rect.x1 - rect.x0;
                m_rows.clear();
                for (std::uint32_t y = rect.y0; y < rect.y1; ++y)
                {
                    const auto row = table.subspan(std::size_t{y} * across + rect.x0, width);
                    m_rows.insert(m_rows.end(), row.begin(), row.end());
                }
                gpu::texture_write_region region{};
                region.mip_level = level;
                region.x = rect.x0;
                region.y = rect.y0;
                region.width = width;
                region.height = rect.y1 - rect.y0;
                (void)m_device->write_texture_region(
                    texture->page_table()->texture, region, m_rows.data(), m_rows.size() * sizeof(std::uint32_t));
            }
            if (dirty)
            {
                m_residency.clear_dirty(id);
            }
        }
    }

    virtual_texturing_stats virtual_texture_system::stats() const noexcept
    {
        virtual_texturing_stats stats = m_stats;
        stats.residency = m_residency.stats();
        return stats;
    }
} // namespace rendering_engine
