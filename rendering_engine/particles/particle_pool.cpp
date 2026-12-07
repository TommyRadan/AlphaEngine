// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/particles/particle_pool.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/resources/texture_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        // Whether a mesh emitter can draw @p mesh: geometry on the GPU in a
        // record with a normal, which the particle draw's mesh variant reads
        // beside the position.
        bool drawable_mesh(const mesh_asset* mesh) noexcept
        {
            if (mesh == nullptr || !mesh->vertex_buffer.valid() || !mesh->index_buffer.valid() ||
                mesh->index_count == 0)
            {
                return false;
            }
            switch (mesh->format)
            {
            case assets::vertex_format::position_normal:
            case assets::vertex_format::position_color_normal:
            case assets::vertex_format::position_uv_normal:
            case assets::vertex_format::position_uv_normal_tangent:
                return true;
            default:
                return false;
            }
        }

        template<typename T>
        const T* at(const std::vector<std::shared_ptr<T>>& items, size_t index) noexcept
        {
            return index < items.size() ? items[index].get() : nullptr;
        }
    } // namespace

    void particle_frame::clear() noexcept
    {
        emitters.clear();
        blocks.clear();
        sort_chunks.clear();
        curves.clear();
        draws.clear();
        largest_sort = 0;
        effects = 0;
        effects_without_room = 0;
    }

    particle_pool::particle_pool(uint32_t capacity)
        : m_ranges(static_cast<uint64_t>(capacity / particle_block_size) * particle_block_size)
    {
    }

    size_t particle_pool::placed_effects() const noexcept
    {
        return static_cast<size_t>(
            std::count_if(m_effects.begin(), m_effects.end(), [](const auto& entry) { return entry.second.placed; }));
    }

    void particle_pool::release(effect_state& state)
    {
        for (emitter_state& emitter : state.emitters)
        {
            if (emitter.range.size != 0)
            {
                m_ranges.free(emitter.range);
            }
        }
        state.emitters.clear();
        state.placed = false;
    }

    bool particle_pool::place(const particle_proxy& proxy, effect_state& state)
    {
        release(state);
        state.effect = proxy.effect;
        state.max_particles = proxy.max_particles;
        state.clear_revision = proxy.clear_revision;
        state.time = 0.0;

        const assets::particle_effect& effect = *proxy.effect;
        const float scale = particle_effect_scale(effect, proxy.max_particles);
        state.emitters.resize(effect.emitters.size());
        for (size_t i = 0; i < effect.emitters.size(); ++i)
        {
            const assets::particle_emitter& emitter = effect.emitters[i];
            const uint32_t capacity = particle_emitter_capacity(emitter.max_particles, scale, emitter.render.sort);
            const std::optional<range_allocator::range> range = m_ranges.allocate(capacity, particle_block_size);
            if (!range.has_value())
            {
                release(state);
                return false;
            }
            state.emitters[i] = emitter_state{*range, 0, 0, true};
        }
        state.placed = true;
        return true;
    }

    void particle_pool::build(std::span<const particle_proxy> proxies, particle_frame& out)
    {
        out.clear();
        ++m_build;

        // The effects whose proxies are gone give their ranges back first,
        // so the frame's new effects find the room.
        for (const particle_proxy& proxy : proxies)
        {
            if (proxy.effect != nullptr && !proxy.effect->emitters.empty())
            {
                m_effects[proxy.id].seen = m_build;
            }
        }
        for (auto it = m_effects.begin(); it != m_effects.end();)
        {
            if (it->second.seen != m_build)
            {
                release(it->second);
                it = m_effects.erase(it);
            }
            else
            {
                ++it;
            }
        }

        for (const particle_proxy& proxy : proxies)
        {
            if (proxy.effect == nullptr || proxy.effect->emitters.empty())
            {
                continue;
            }
            effect_state& state = m_effects[proxy.id];
            if (!proxy.active)
            {
                continue;
            }
            if (!state.placed || state.effect != proxy.effect || state.max_particles != proxy.max_particles)
            {
                if (!place(proxy, state))
                {
                    ++out.effects_without_room;
                    if (!state.warned)
                    {
                        LOG_WRN("particles: no room in the particle budget (%u particles, %u used) for an effect; "
                                "it is not drawn until room frees up",
                                capacity(),
                                used());
                        state.warned = true;
                    }
                    continue;
                }
            }
            if (proxy.clear_revision != state.clear_revision)
            {
                state.clear_revision = proxy.clear_revision;
                for (emitter_state& emitter : state.emitters)
                {
                    emitter.head = 0;
                    emitter.reset = true;
                }
            }

            ++out.effects;
            const auto dt = std::max(proxy.delta_seconds, 0.0f);
            state.time += static_cast<double>(dt);
            const assets::particle_effect& effect = *proxy.effect;
            for (size_t i = 0; i < effect.emitters.size(); ++i)
            {
                const assets::particle_emitter& emitter = effect.emitters[i];
                emitter_state& ring = state.emitters[i];
                const auto capacity = static_cast<uint32_t>(ring.range.size);
                const particle_emitter_frame frame =
                    i < proxy.emitters.size() ? proxy.emitters[i] : particle_emitter_frame{};
                const uint32_t spawns = std::min(frame.spawn_count, capacity);

                const mesh_asset* mesh = at(proxy.meshes, i);
                const texture_asset* texture = at(proxy.textures, i);
                if (emitter.render.mode == assets::particle_render_mode::mesh && !drawable_mesh(mesh))
                {
                    // Nothing to draw it with: its ring stands still.
                    continue;
                }

                particle_emitter_placement placement{};
                placement.world = proxy.world;
                placement.previous_world = proxy.previous_world;
                placement.first_particle = static_cast<uint32_t>(ring.range.offset);
                placement.capacity = capacity;
                placement.head = ring.head;
                placement.spawn_count = spawns;
                placement.serial = ring.serial;
                placement.seed = emitter.seed * 0x9E3779B9u + proxy.seed * 0x85EBCA6Bu + static_cast<uint32_t>(i);
                placement.reset = ring.reset;
                placement.first_block = static_cast<uint32_t>(out.blocks.size());
                placement.curve_row = static_cast<uint32_t>(out.curves.size());
                placement.first_sort_chunk = static_cast<uint32_t>(out.sort_chunks.size());
                placement.delta_seconds = dt;
                placement.time = static_cast<float>(state.time);
                placement.textured = texture != nullptr && texture->texture.valid();
                if (emitter.render.mode == assets::particle_render_mode::mesh)
                {
                    // Drawn whole: a streamed mesh is held whole for it.
                    mesh->ask_whole();
                    placement.index_count = mesh->index_count;
                    placement.first_index = mesh->first_index;
                    placement.base_vertex = mesh->base_vertex;
                }

                const auto index = static_cast<uint32_t>(out.emitters.size());
                out.emitters.push_back(pack_particle_emitter(emitter, frame.controls, placement));
                bake_particle_curves(emitter, out.curves);
                for (uint32_t block = 0; block < capacity / particle_block_size; ++block)
                {
                    out.blocks.push_back({index, placement.first_particle + block * particle_block_size});
                }
                if (emitter.render.sort)
                {
                    for (uint32_t chunk = 0; chunk < capacity / particle_sort_chunk; ++chunk)
                    {
                        out.sort_chunks.push_back({index, chunk});
                    }
                    out.largest_sort = std::max(out.largest_sort, capacity);
                }
                out.draws.push_back({index,
                                     emitter.render.mode,
                                     emitter.render.blend,
                                     emitter.render.sort,
                                     placement.textured ? texture : nullptr,
                                     mesh});

                ring.head = (ring.head + spawns) % capacity;
                ring.serial += spawns;
                ring.reset = false;
            }
        }
    }
} // namespace rendering_engine
