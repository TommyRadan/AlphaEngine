// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/texture_streamer.hpp>

#include <algorithm>
#include <climits>
#include <cmath>
#include <unordered_map>
#include <utility>

#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <core/math/math.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/resources/texture_residency.hpp>
#include <rendering_engine/resources/texture_upload.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr std::uint64_t mib = 1024ull * 1024ull;

        // The finest level whose larger side is at most @p floor_size texels.
        std::uint32_t floor_level_for(const assets::ktx2_layout& layout, unsigned int floor_size)
        {
            const auto count = static_cast<std::uint32_t>(layout.levels.size());
            std::uint32_t level = 0;
            while (level + 1 < count && std::max(layout.width >> level, layout.height >> level) > floor_size)
            {
                ++level;
            }
            return level;
        }

        // The byte range of levels @p first to the last: one run of the
        // file, since the levels lie smallest first, back to back.
        struct level_range
        {
            std::uint64_t offset;
            std::uint64_t size;
        };

        level_range range_of(const assets::ktx2_layout& layout, std::uint32_t first)
        {
            const assets::ktx2_level& smallest = layout.levels.back();
            const assets::ktx2_level& largest = layout.levels[first];
            return {smallest.offset, largest.offset + largest.length - smallest.offset};
        }

        residency_input input_of(const assets::ktx2_layout& layout, std::uint32_t floor_level, float demand)
        {
            residency_input input;
            input.width = layout.width;
            input.height = layout.height;
            input.level_count = static_cast<std::uint32_t>(layout.levels.size());
            input.floor_level = floor_level;
            input.demand_pixels = demand;
            return input;
        }

        // Uploads levels @p first to the last of @p layout from @p bytes, the
        // range range_of gives, as a texture for @p space.
        uploaded_texture upload_levels(gpu::device& device,
                                       const assets::ktx2_layout& layout,
                                       std::uint32_t first,
                                       const std::vector<std::byte>& bytes,
                                       assets::color_space space,
                                       const std::string& label)
        {
            const level_range range = range_of(layout, first);
            if (bytes.size() != range.size)
            {
                LOG_ERR("texture streaming: '%s' read %zu bytes for levels from %u, not %llu",
                        label.c_str(),
                        bytes.size(),
                        first,
                        static_cast<unsigned long long>(range.size));
                return {};
            }
            assets::decoded_texture decoded;
            decoded.format = assets::texel_format::rgba8;
            decoded.width = std::max(1u, layout.width >> first);
            decoded.height = std::max(1u, layout.height >> first);
            for (std::size_t level = first; level < layout.levels.size(); ++level)
            {
                const auto begin =
                    bytes.begin() + static_cast<std::ptrdiff_t>(layout.levels[level].offset - range.offset);
                decoded.levels.emplace_back(begin, begin + static_cast<std::ptrdiff_t>(layout.levels[level].length));
            }
            uploaded_texture uploaded = upload_decoded(device, decoded, space, label);
            // The asset keeps the source's size whatever is resident.
            uploaded.width = layout.width;
            uploaded.height = layout.height;
            return uploaded;
        }
    } // namespace

    void collect_texture_demand(const render_world& world, float viewport_height, std::vector<texture_demand>& out)
    {
        PROFILE_SCOPE("texture streaming demand");
        out.clear();
        const camera_proxy* camera = world.camera(world.active_camera());
        if (camera == nullptr)
        {
            return;
        }
        const core::math::vec3 eye{camera->world.m[12], camera->world.m[13], camera->world.m[14]};
        // The projection's vertical scale: cot(fov / 2) for a perspective
        // camera, 2 / height for an orthographic one, whose w row is constant.
        const float scale_y = std::fabs(camera->projection.m[5]);
        const bool perspective = camera->projection.m[11] != 0.0f;

        std::unordered_map<const texture_asset*, float> largest;
        std::vector<const texture_asset*> textures;
        for (const mesh_proxy& proxy : world.meshes())
        {
            const mesh_description& source = proxy.source;
            if (!proxy.visible || source.overlay || source.mat == nullptr || !source.bounds.has_value() ||
                (source.layer_mask & camera->culling_mask) == 0u || !camera->frustum.intersects(proxy.world_bounds))
            {
                continue;
            }
            const float radius = core::math::length(proxy.world_bounds.extents());
            float pixels = 0.0f;
            if (perspective)
            {
                const float distance = core::math::length(proxy.world_bounds.center() - eye);
                pixels = distance > radius ? radius * scale_y * viewport_height / distance : viewport_height * 4.0f;
            }
            else
            {
                pixels = radius * scale_y * viewport_height;
            }
            textures.clear();
            source.mat->collect_texture_assets(textures);
            for (const texture_asset* texture : textures)
            {
                float& entry = largest[texture];
                entry = std::max(entry, pixels);
            }
        }
        out.reserve(largest.size());
        for (const auto& [texture, pixels] : largest)
        {
            out.push_back({texture, pixels});
        }
    }

    texture_streamer::~texture_streamer()
    {
        quit();
    }

    void texture_streamer::init(gpu::device& device, core::async_io* io, const streaming_settings& settings)
    {
        m_device = &device;
        m_io = io;
        m_settings = settings;
        m_stats = {};
        m_stats.budget_bytes = static_cast<std::uint64_t>(settings.texture_budget_mb) * mib;
        if (enabled())
        {
            LOG_INF("texture streaming: on, budget %u MiB, floor %u texels, %u KiB uploaded per frame at most",
                    settings.texture_budget_mb,
                    settings.floor_size,
                    settings.upload_kb_per_frame);
        }
    }

    void texture_streamer::quit()
    {
        for (const std::unique_ptr<entry>& item : m_entries)
        {
            if (item->ticket.valid() && !item->ticket.cancel())
            {
                item->ticket.wait();
            }
        }
        m_entries.clear();
        m_device = nullptr;
        m_io = nullptr;
    }

    std::shared_ptr<texture_asset>
    texture_streamer::try_load(const std::filesystem::path& file, assets::color_space space, const std::string& label)
    {
        if (!enabled())
        {
            return nullptr;
        }
        core::vfs& files = core::default_vfs();
        std::vector<std::byte> header;
        if (!files.read_file_range(file, 0, assets::ktx2_header_size, header))
        {
            return nullptr;
        }
        const std::optional<std::uint32_t> count = assets::ktx2_level_count(header.data(), header.size());
        if (!count.has_value() || *count < 2 || *count > 32)
        {
            return nullptr;
        }
        std::vector<std::byte> index;
        if (!files.read_file_range(file, 0, assets::ktx2_index_size(*count), index))
        {
            return nullptr;
        }
        std::optional<assets::ktx2_layout> layout = assets::read_ktx2_layout(index.data(), index.size());
        if (!layout.has_value() || !assets::ktx2_streamable(*layout))
        {
            return nullptr;
        }

        PROFILE_SCOPE("texture streaming load");
        const std::uint32_t floor_level = floor_level_for(*layout, m_settings.floor_size);
        const level_range range = range_of(*layout, floor_level);
        std::vector<std::byte> bytes;
        std::string error;
        if (!files.read_file_range(file, range.offset, range.size, bytes, &error))
        {
            LOG_ERR("texture streaming: could not read '%s': %s", label.c_str(), error.c_str());
            return nullptr;
        }
        m_stats.read_bytes_total += bytes.size();
        const uploaded_texture uploaded = upload_levels(*m_device, *layout, floor_level, bytes, space, label);
        if (!uploaded.texture.valid())
        {
            return nullptr;
        }
        std::shared_ptr<texture_asset> asset = make_asset(*m_device, uploaded);

        auto item = std::make_unique<entry>();
        item->asset = asset;
        item->file = file;
        item->label = label;
        item->space = space;
        item->layout = std::move(*layout);
        item->floor_level = floor_level;
        item->resident_first = floor_level;
        m_entries.push_back(std::move(item));
        LOG_DBG("texture streaming: '%s' (%ux%u, %zu levels) streams from level %u",
                label.c_str(),
                uploaded.width,
                uploaded.height,
                m_entries.back()->layout.levels.size(),
                floor_level);
        return asset;
    }

    void texture_streamer::request(entry& item, std::uint32_t first, int priority)
    {
        const level_range range = range_of(item.layout, first);
        item.reading_first = first;
        item.ticket = m_io->read({.path = item.file, .offset = range.offset, .size = range.size, .priority = priority});
    }

    bool texture_streamer::complete(entry& item, std::uint64_t& uploaded)
    {
        if (item.ticket.status() == core::io_status::failed)
        {
            LOG_WRN("texture streaming: could not read '%s' (%s); it keeps the levels it holds",
                    item.label.c_str(),
                    item.ticket.error().c_str());
            item.ticket = {};
            item.failed = true;
            return true;
        }
        if (item.ticket.status() != core::io_status::done)
        {
            item.ticket = {};
            return true;
        }
        const std::uint64_t size = range_of(item.layout, item.reading_first).size;
        const std::uint64_t allowance = static_cast<std::uint64_t>(m_settings.upload_kb_per_frame) * 1024u;
        if (uploaded > 0 && uploaded + size > allowance)
        {
            return false;
        }
        std::vector<std::byte> bytes = item.ticket.take_bytes();
        item.ticket = {};
        m_stats.read_bytes_total += bytes.size();
        const std::shared_ptr<texture_asset> asset = item.asset.lock();
        if (asset == nullptr)
        {
            return true;
        }
        PROFILE_SCOPE("texture streaming upload");
        const uploaded_texture texture =
            upload_levels(*m_device, item.layout, item.reading_first, bytes, item.space, item.label);
        if (!texture.texture.valid())
        {
            item.failed = true;
            return true;
        }
        replace(*m_device, *asset, texture);
        LOG_TRC("texture streaming: '%s' now holds levels from %u (was %u)",
                item.label.c_str(),
                item.reading_first,
                item.resident_first);
        item.resident_first = item.reading_first;
        uploaded += size;
        ++m_stats.transitions;
        return true;
    }

    void texture_streamer::update(std::span<const texture_demand> demands)
    {
        if (!enabled())
        {
            return;
        }
        PROFILE_SCOPE("texture streaming");
        m_stats.uploaded_bytes = 0;
        m_stats.transitions = 0;

        // Forget the textures every holder let go of.
        std::erase_if(m_entries,
                      [](const std::unique_ptr<entry>& item)
                      {
                          if (!item->asset.expired())
                          {
                              return false;
                          }
                          if (item->ticket.valid() && !item->ticket.cancel())
                          {
                              item->ticket.wait();
                          }
                          return true;
                      });

        // Upload what the I/O thread finished, within the frame's allowance.
        std::uint64_t uploaded = 0;
        for (const std::unique_ptr<entry>& item : m_entries)
        {
            if (item->ticket.valid() && item->ticket.ready())
            {
                complete(*item, uploaded);
            }
        }
        m_stats.uploaded_bytes = uploaded;

        // Plan the resident levels from this frame's demand and the budget.
        std::unordered_map<const texture_asset*, float> demand_of;
        for (const texture_demand& demand : demands)
        {
            float& pixels = demand_of[demand.texture];
            pixels = std::max(pixels, demand.pixels);
        }
        std::vector<residency_input> inputs;
        inputs.reserve(m_entries.size());
        for (const std::unique_ptr<entry>& item : m_entries)
        {
            const auto found = demand_of.find(item->asset.lock().get());
            inputs.push_back(
                input_of(item->layout, item->floor_level, found != demand_of.end() ? found->second : 0.0f));
        }
        const std::vector<std::uint32_t> plan = plan_residency(inputs, m_stats.budget_bytes);

        // Queue the reads the plan needs: evictions first, since they free
        // memory and read little, then the finest levels asked for, the
        // largest on screen first.
        std::size_t pending = 0;
        std::vector<std::size_t> wanted;
        m_stats.resident_bytes = 0;
        m_stats.wanted_bytes = 0;
        for (std::size_t i = 0; i < m_entries.size(); ++i)
        {
            entry& item = *m_entries[i];
            m_stats.resident_bytes += resident_bytes(inputs[i], item.resident_first);
            m_stats.wanted_bytes += resident_bytes(inputs[i], wanted_level(inputs[i]));
            if (item.ticket.valid())
            {
                ++pending;
                // A queued read the plan no longer wants is dropped.
                if (item.reading_first != plan[i] && item.ticket.cancel())
                {
                    item.ticket = {};
                    --pending;
                }
            }
        }
        for (std::size_t i = 0; i < m_entries.size(); ++i)
        {
            const entry& item = *m_entries[i];
            if (!item.failed && !item.ticket.valid() && plan[i] != item.resident_first)
            {
                wanted.push_back(i);
            }
        }
        std::sort(wanted.begin(),
                  wanted.end(),
                  [&](std::size_t a, std::size_t b)
                  {
                      const bool evict_a = plan[a] > m_entries[a]->resident_first;
                      const bool evict_b = plan[b] > m_entries[b]->resident_first;
                      if (evict_a != evict_b)
                      {
                          return evict_a;
                      }
                      return inputs[a].demand_pixels > inputs[b].demand_pixels;
                  });
        for (const std::size_t i : wanted)
        {
            if (pending >= m_settings.max_pending_reads)
            {
                break;
            }
            entry& item = *m_entries[i];
            const bool evict = plan[i] > item.resident_first;
            const int priority =
                evict ? INT_MAX / 2
                      : static_cast<int>(std::min(inputs[i].demand_pixels, static_cast<float>(INT_MAX / 4)));
            request(item, plan[i], priority);
            ++pending;
        }
        m_stats.textures = m_entries.size();
        m_stats.pending_reads = pending;
    }
} // namespace rendering_engine
