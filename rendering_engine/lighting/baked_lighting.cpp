// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/lighting/baked_lighting.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>

#include <core/log.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        // Past this many warned keys the set starts over, so it never grows
        // without bound in a long session; a key may then warn once more.
        constexpr std::size_t max_warned = 4096;
    } // namespace

    uint32_t lightmap_max_level(const assets::lightmap& lightmap) noexcept
    {
        if (lightmap.levels.empty() || lightmap.resolution() == 0)
        {
            return 0;
        }
        const auto last_of_chain = static_cast<uint32_t>(std::bit_width(lightmap.resolution())) - 1;
        return std::min(last_of_chain, static_cast<uint32_t>(lightmap.levels.size()) - 1);
    }

    baked_lighting_placement place_lightmap(uint32_t page,
                                            uint32_t page_size,
                                            const assets::lightmap& lightmap,
                                            const core::math::vec4& own,
                                            uint32_t run_offset,
                                            int32_t base_vertex,
                                            bool vertex_index_includes_base) noexcept
    {
        baked_lighting_placement placed;
        placed.page = page;
        placed.max_level = lightmap_max_level(lightmap);
        // The UV is read at the run's start plus the vertex's index within
        // the geometry; a device whose vertex index counts the base vertex
        // takes it back out here (unsigned arithmetic wraps to the same
        // index the shader's sum lands on).
        placed.uv_base = run_offset;
        if (vertex_index_includes_base)
        {
            placed.uv_base -= static_cast<uint32_t>(base_vertex);
        }
        // The proxy's scale and offset place its UVs in the lightmap, and the
        // lightmap fills the page's corner.
        placed.fill = page_size != 0 ? static_cast<float>(lightmap.resolution()) / static_cast<float>(page_size) : 1.0f;
        placed.scale_offset =
            core::math::vec4{own.x * placed.fill, own.y * placed.fill, own.z * placed.fill, own.w * placed.fill};
        return placed;
    }

    core::math::vec2 clamp_lightmap_uv(const core::math::vec2& uv, float level, float fill, uint32_t page_size) noexcept
    {
        const float texel = std::exp2(std::ceil(std::max(level, 0.0f))) / static_cast<float>(std::max(page_size, 1u));
        const float low = 0.5f * texel;
        const float high = std::max(fill - 0.5f * texel, low);
        return core::math::vec2{std::clamp(uv.x, low, high), std::clamp(uv.y, low, high)};
    }

    void lightmap_page_table::assign(std::span<const assets::lightmap* const> named)
    {
        m_taken.clear();
        m_refused = 0;
        // The pages of lightmaps no longer named are free.
        for (const assets::lightmap*& held : m_pages)
        {
            if (held != nullptr && std::find(named.begin(), named.end(), held) == named.end())
            {
                held = nullptr;
            }
        }
        for (const assets::lightmap* lightmap : named)
        {
            if (page_of(lightmap).has_value())
            {
                continue;
            }
            auto free = std::find(m_pages.begin(), m_pages.end(), nullptr);
            if (free == m_pages.end())
            {
                if (m_pages.size() >= m_max_pages)
                {
                    ++m_refused;
                    continue;
                }
                m_pages.push_back(nullptr);
                free = m_pages.end() - 1;
            }
            *free = lightmap;
            m_taken.emplace_back(lightmap, static_cast<uint32_t>(free - m_pages.begin()));
        }
        while (!m_pages.empty() && m_pages.back() == nullptr)
        {
            m_pages.pop_back();
        }
    }

    std::optional<uint32_t> lightmap_page_table::page_of(const assets::lightmap* lightmap) const
    {
        const auto found = std::find(m_pages.begin(), m_pages.end(), lightmap);
        if (lightmap == nullptr || found == m_pages.end())
        {
            return std::nullopt;
        }
        return static_cast<uint32_t>(found - m_pages.begin());
    }

    uint32_t lightmap_page_table::depth() const noexcept
    {
        return static_cast<uint32_t>(m_pages.size());
    }

    baked_lighting::baked_lighting(gpu::device& device, uint32_t page_size, uint32_t max_pages)
        : m_device{&device}, m_page_size{std::bit_floor(std::max(page_size, 1u))},
          m_page_levels{static_cast<uint32_t>(std::bit_width(std::bit_floor(std::max(page_size, 1u))))},
          m_max_pages{std::max(max_pages, 1u)},
          m_vertex_index_includes_base{device.features().vertex_index_includes_base_vertex},
          m_table{std::max(max_pages, 1u)}
    {
    }

    baked_lighting::~baked_lighting()
    {
        release_array();
        if (m_uv_buffer.valid())
        {
            m_device->destroy(m_uv_buffer);
        }
    }

    bool baked_lighting::lightmapped(const mesh_proxy& proxy) const
    {
        const mesh_description& source = proxy.source;
        if (source.lightmap == nullptr || source.mesh == nullptr)
        {
            return false;
        }
        const mesh_asset& geometry = *source.mesh;
        return !source.instanced && source.placed && !source.overlay &&
               (source.mat == nullptr || !source.mat->is_skinned()) && geometry.morph_target_count == 0 &&
               !geometry.lightmap_uvs.empty() && geometry.lightmap_uvs.size() == geometry.vertex_count;
    }

    bool baked_lighting::first_warning(const void* key)
    {
        if (m_warned.size() >= max_warned)
        {
            m_warned.clear();
        }
        return m_warned.insert(key).second;
    }

    std::array<float, irradiance_volume_record_floats> pack_irradiance_volume(const core::math::mat4& world,
                                                                              const assets::irradiance_volume& volume,
                                                                              uint32_t page) noexcept
    {
        std::array<float, irradiance_volume_record_floats> record{};
        // The pose without its scale: distances in the volume's local space
        // are world distances, as the probes' visibility measured them.
        core::math::mat4 pose = world;
        float* columns = pose.data();
        for (std::size_t column = 0; column < 3; ++column)
        {
            float* axis = columns + column * 4;
            const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            if (length > 0.0f)
            {
                axis[0] /= length;
                axis[1] /= length;
                axis[2] /= length;
            }
        }
        const core::math::mat4 to_local = core::math::inverse(pose);
        const float* m = to_local.data();
        // Three rows of the world-to-local matrix (column-major storage).
        for (std::size_t row = 0; row < 3; ++row)
        {
            for (std::size_t column = 0; column < 4; ++column)
            {
                record[row * 4 + column] = m[column * 4 + row];
            }
        }
        record[12] = std::bit_cast<float>(volume.counts[0]);
        record[13] = std::bit_cast<float>(volume.counts[1]);
        record[14] = std::bit_cast<float>(volume.counts[2]);
        record[15] = std::bit_cast<float>(page);
        record[16] = std::bit_cast<float>(volume.tiles_across());
        record[17] = volume.size.x;
        record[18] = volume.size.y;
        record[19] = volume.size.z;
        // A fifth of the closest probes' spacing: far enough off a surface
        // that its own probes' distances do not hide it.
        float spacing = volume.size.x / static_cast<float>(std::max(volume.counts[0], 2u) - 1);
        spacing = std::min(spacing, volume.size.y / static_cast<float>(std::max(volume.counts[1], 2u) - 1));
        spacing = std::min(spacing, volume.size.z / static_cast<float>(std::max(volume.counts[2], 2u) - 1));
        record[20] = 0.2f * spacing;
        return record;
    }

    void baked_lighting::update(const render_world& world)
    {
        // The lightmaps and the geometry the frame's lightmapped draws name,
        // each once, in the order first named; then the drawn volumes'
        // probe tiles, each a page like a lightmap.
        std::vector<const assets::lightmap*> named;
        std::unordered_map<const assets::lightmap*, std::shared_ptr<const assets::lightmap>> holding;
        std::vector<std::shared_ptr<const mesh_asset>> drawn;
        std::unordered_set<const mesh_asset*> seen;
        for (const mesh_proxy& proxy : world.meshes())
        {
            const mesh_description& source = proxy.source;
            // A mesh still loading names its lightmap before it has geometry
            // to draw it with; it is drawn with it once it does.
            if (source.lightmap == nullptr || source.mesh == nullptr || m_failed || m_dynamic_only)
            {
                continue;
            }
            if (!lightmapped(proxy))
            {
                if (first_warning(source.mesh.get()))
                {
                    LOG_WRN("%s: names a lightmap but is instanced, skinned, morphed or has no lightmap UV per "
                            "vertex; drawn without it",
                            source.name);
                }
                continue;
            }
            const assets::lightmap& lightmap = *source.lightmap;
            const uint32_t resolution = lightmap.resolution();
            if (resolution == 0 || resolution > m_page_size || !std::has_single_bit(resolution))
            {
                if (first_warning(source.lightmap.get()))
                {
                    LOG_WRN("baked lighting: a lightmap %u texels across is not a power of two at most "
                            "graphics.lightmap_page_size (%u); its meshes are drawn without it",
                            resolution,
                            m_page_size);
                }
                continue;
            }
            if (holding.emplace(source.lightmap.get(), source.lightmap).second)
            {
                named.push_back(source.lightmap.get());
            }
            if (seen.insert(source.mesh.get()).second)
            {
                drawn.push_back(source.mesh);
            }
        }

        // Each volume with the probes it lights with: its dynamic ones where
        // the store keeps them, else its baked ones.
        struct drawn_volume
        {
            const irradiance_volume_proxy* proxy;
            const std::shared_ptr<const assets::irradiance_volume>* probes;
            bool dynamic;
        };
        std::vector<drawn_volume> volumes;
        for (const irradiance_volume_proxy& proxy : world.irradiance_volumes())
        {
            const bool dynamic = m_dynamic && proxy.dynamic != nullptr;
            const std::shared_ptr<const assets::irradiance_volume>& probes = dynamic ? proxy.dynamic : proxy.volume;
            if (!proxy.enabled || probes == nullptr || m_failed || (m_dynamic_only && !dynamic))
            {
                continue;
            }
            const assets::lightmap* tiles = &probes->atlas;
            if (probes->atlas.resolution() > m_page_size)
            {
                if (first_warning(tiles))
                {
                    LOG_WRN("baked lighting: an irradiance volume of %u probes needs %u texels across, more than "
                            "graphics.lightmap_page_size (%u); it lights nothing",
                            probes->probe_count(),
                            probes->atlas.resolution(),
                            m_page_size);
                }
                continue;
            }
            if (holding.emplace(tiles, std::shared_ptr<const assets::lightmap>{probes, tiles}).second)
            {
                named.push_back(tiles);
            }
            volumes.push_back(drawn_volume{&proxy, &probes, dynamic});
        }

        m_table.assign(named);
        if (m_table.refused() > 0 && first_warning(&m_table))
        {
            LOG_WRN("baked lighting: every one of the %u lightmap pages (graphics.lightmap_pages) is taken; %zu "
                    "lightmaps' meshes are drawn without them",
                    m_max_pages,
                    m_table.refused());
        }
        m_held = std::move(holding);
        for (auto it = m_uploads.begin(); it != m_uploads.end();)
        {
            it = m_held.contains(it->first) ? std::next(it) : m_uploads.erase(it);
        }

        // The array follows the pages held: freed with the last one, made
        // deeper (every lightmap uploaded again) when a page lies past it,
        // else only the new lightmaps uploaded.
        const uint32_t depth = m_table.depth();
        if (depth == 0)
        {
            release_array();
        }
        else if (depth > m_layers)
        {
            const uint32_t layers = std::min(std::bit_ceil(depth), m_max_pages);
            if (make_array(layers))
            {
                for (const assets::lightmap* lightmap : named)
                {
                    if (const std::optional<uint32_t> page = m_table.page_of(lightmap); page.has_value())
                    {
                        upload(*page, *lightmap);
                    }
                }
            }
        }
        else
        {
            for (const auto& [lightmap, page] : m_table.taken())
            {
                upload(page, *lightmap);
            }
        }

        // The volumes that hold a page, packed for the shader.
        std::vector<float> records;
        m_dynamic_slots.clear();
        for (const drawn_volume& drawn : volumes)
        {
            const assets::irradiance_volume& probes = **drawn.probes;
            if (const std::optional<uint32_t> page = m_table.page_of(&probes.atlas);
                page.has_value() && *page < m_layers)
            {
                const std::array<float, irradiance_volume_record_floats> record =
                    pack_irradiance_volume(drawn.proxy->world, probes, *page);
                records.insert(records.end(), record.begin(), record.end());
                if (drawn.dynamic)
                {
                    dynamic_irradiance_slot slot{};
                    slot.world = drawn.proxy->world;
                    slot.counts = probes.counts;
                    slot.size = probes.size;
                    slot.page = *page;
                    slot.tiles_across = probes.tiles_across();
                    const auto uploads = m_uploads.find(&probes.atlas);
                    slot.uploads = uploads != m_uploads.end() ? uploads->second : 0;
                    slot.key = &probes;
                    m_dynamic_slots.push_back(slot);
                }
            }
        }

        // The UV runs follow the drawn geometry; the buffer is written again
        // only when that set or the volumes' records change.
        bool same = drawn.size() == m_runs.size();
        for (std::size_t i = 0; same && i < drawn.size(); ++i)
        {
            same = drawn[i] == m_runs[i].mesh;
        }
        if (!same || records != m_volume_records)
        {
            m_volume_records = std::move(records);
            m_runs.clear();
            m_run_of.clear();
            // The first two floats are the header: the volumes' count and
            // where their records start.
            uint32_t offset = 1;
            for (const std::shared_ptr<const mesh_asset>& mesh : drawn)
            {
                m_run_of.emplace(mesh.get(), static_cast<uint32_t>(m_runs.size()));
                m_runs.push_back(uv_run{mesh, offset});
                offset += static_cast<uint32_t>(mesh->lightmap_uvs.size());
            }
            write_uvs();
        }
    }

    bool baked_lighting::make_array(uint32_t layers)
    {
        release_array();
        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2_array;
        descriptor.format = gpu::texture_format::rgba16_float;
        descriptor.width = m_page_size;
        descriptor.height = m_page_size;
        descriptor.array_layers = layers;
        descriptor.mip_level_count = m_page_levels;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_copy_dst;
        if (m_dynamic)
        {
            // The dynamic volumes' probes are written in a compute pass.
            descriptor.usage |= gpu::texture_usage_storage;
        }
        descriptor.min_filter = gpu::filter_mode::linear;
        descriptor.mag_filter = gpu::filter_mode::linear;
        descriptor.mipmap_filter = gpu::mipmap_mode::linear;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        descriptor.address_w = gpu::address_mode::clamp_edge;
        m_atlas = m_device->create_texture(descriptor);
        if (!m_atlas.valid())
        {
            LOG_ERR("baked lighting: could not create %u lightmap pages of %ux%u; meshes are drawn without their "
                    "lightmaps",
                    layers,
                    m_page_size,
                    m_page_size);
            m_failed = true;
            return false;
        }
        m_device->set_debug_name(m_atlas, "lightmap pages");
        m_layers = layers;
        // Device memory is not zeroed: every texel of every level is cleared,
        // so a page's texels outside its lightmap hold nothing undefined.
        const std::vector<std::uint16_t> zeros(static_cast<std::size_t>(m_page_size) * m_page_size * 4, 0);
        for (uint32_t layer = 0; layer < layers; ++layer)
        {
            for (uint32_t level = 0; level < m_page_levels; ++level)
            {
                const uint32_t size = std::max(m_page_size >> level, 1u);
                gpu::texture_write_region region{};
                region.mip_level = level;
                region.layer = layer;
                region.width = size;
                region.height = size;
                m_device->write_texture_region(
                    m_atlas, region, zeros.data(), static_cast<std::size_t>(size) * size * 4 * sizeof(std::uint16_t));
            }
        }
        return true;
    }

    void baked_lighting::release_array()
    {
        if (m_atlas.valid())
        {
            m_device->destroy(m_atlas);
            m_atlas = {};
        }
        m_layers = 0;
    }

    bool baked_lighting::upload(uint32_t layer, const assets::lightmap& lightmap)
    {
        if (!m_atlas.valid() || layer >= m_layers)
        {
            return false;
        }
        ++m_uploads[&lightmap];
        // The lightmap's levels go to the page's corner, level for level; the
        // draws sample no smaller level than its last (lightmap_max_level).
        const auto levels = std::min<std::size_t>(lightmap.levels.size(), m_page_levels);
        for (std::size_t level = 0; level < levels; ++level)
        {
            const assets::half_float_level& held = lightmap.levels[level];
            gpu::texture_write_region region{};
            region.mip_level = static_cast<uint32_t>(level);
            region.layer = layer;
            region.width = held.size;
            region.height = held.size;
            if (!m_device->write_texture_region(
                    m_atlas, region, held.texels.data(), held.texels.size() * sizeof(std::uint16_t)))
            {
                LOG_ERR("baked lighting: could not upload a lightmap into page %u", layer);
                return false;
            }
        }
        return true;
    }

    bool baked_lighting::enable_dynamic_volumes()
    {
        const gpu::device_features& features = m_device->features();
        m_dynamic = features.compute &&
                    (m_device->format_support(gpu::texture_format::rgba16_float) & gpu::texture_usage_storage) != 0;
        return m_dynamic;
    }

    void baked_lighting::write_uvs()
    {
        if (m_uv_buffer.valid())
        {
            m_device->destroy(m_uv_buffer);
            m_uv_buffer = {};
        }
        // The header (the volumes' count and the index of their first
        // record, both as the bits of a float), the UV runs, then the
        // volumes' records, two floats to an element.
        std::vector<core::math::vec2> uvs(1);
        for (const uv_run& run : m_runs)
        {
            uvs.insert(uvs.end(), run.mesh->lightmap_uvs.begin(), run.mesh->lightmap_uvs.end());
        }
        const auto volume_count = static_cast<uint32_t>(m_volume_records.size() / irradiance_volume_record_floats);
        uvs[0] = core::math::vec2{std::bit_cast<float>(volume_count),
                                  std::bit_cast<float>(static_cast<uint32_t>(uvs.size()))};
        for (std::size_t i = 0; i + 1 < m_volume_records.size(); i += 2)
        {
            uvs.emplace_back(m_volume_records[i], m_volume_records[i + 1]);
        }
        if (uvs.size() == 1)
        {
            return;
        }
        gpu::buffer_descriptor descriptor{};
        descriptor.size = uvs.size() * sizeof(core::math::vec2);
        descriptor.usage = gpu::buffer_usage_storage;
        descriptor.initial_data = uvs.data();
        m_uv_buffer = m_device->create_buffer(descriptor);
        if (m_uv_buffer.valid())
        {
            m_device->set_debug_name(m_uv_buffer, "baked lighting data");
        }
        else
        {
            LOG_ERR("baked lighting: could not create the baked lighting data of %zu elements", uvs.size());
        }
    }

    std::optional<baked_lighting_placement> baked_lighting::placement(const mesh_proxy& proxy) const
    {
        if (!m_atlas.valid() || !m_uv_buffer.valid() || !lightmapped(proxy))
        {
            return std::nullopt;
        }
        const std::optional<uint32_t> page = m_table.page_of(proxy.source.lightmap.get());
        const auto run = m_run_of.find(proxy.source.mesh.get());
        if (!page.has_value() || *page >= m_layers || run == m_run_of.end())
        {
            return std::nullopt;
        }
        return place_lightmap(*page,
                              m_page_size,
                              *proxy.source.lightmap,
                              proxy.source.lightmap_scale_offset,
                              m_runs[run->second].offset,
                              proxy.source.mesh->base_vertex,
                              m_vertex_index_includes_base);
    }

    baked_lighting_data baked_lighting::data() const noexcept
    {
        if (!m_atlas.valid() || !m_uv_buffer.valid())
        {
            return {};
        }
        return baked_lighting_data{m_atlas, m_uv_buffer};
    }

    uint32_t baked_lighting::pages_in_use() const noexcept
    {
        return static_cast<uint32_t>(m_held.size());
    }
} // namespace rendering_engine
