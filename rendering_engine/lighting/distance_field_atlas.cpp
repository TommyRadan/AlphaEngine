// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/distance_field_atlas.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        namespace math = core::math;

        // The tables hold this many entries per brick of the pool: a field's
        // uniform bricks outnumber its kept ones.
        constexpr uint32_t tables_per_brick = 8;

        gpu::buffer make_storage(gpu::device& device, std::size_t size, const char* name)
        {
            gpu::buffer_descriptor descriptor{};
            descriptor.size = size;
            descriptor.usage = gpu::buffer_usage_storage;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            const gpu::buffer buffer = device.create_buffer(descriptor);
            if (buffer.valid())
            {
                device.set_debug_name(buffer, name);
            }
            return buffer;
        }
    } // namespace

    gpu_distance_field_record pack_distance_field_record(const assets::mesh_distance_field& field,
                                                         uint32_t table) noexcept
    {
        gpu_distance_field_record record{};
        record.origin = {field.origin.x, field.origin.y, field.origin.z};
        record.voxel_size = field.voxel_size;
        record.bricks = field.bricks;
        record.band = field.band;
        record.table = table;
        return record;
    }

    std::vector<uint32_t> place_brick_table(const assets::mesh_distance_field& field, uint32_t first_slot)
    {
        std::vector<uint32_t> table = field.brick_table;
        for (uint32_t& entry : table)
        {
            if ((entry & assets::distance_field_uniform_brick) == 0)
            {
                entry += first_slot;
            }
        }
        return table;
    }

    gpu_distance_field_instance pack_distance_field_instance(const core::math::mat4& world, uint32_t record) noexcept
    {
        gpu_distance_field_instance instance{};
        const math::mat4 inverse = math::inverse(world);
        // mat4 is column major: element (row r, column c) is m[c * 4 + r].
        for (std::size_t r = 0; r < 3; ++r)
        {
            for (std::size_t c = 0; c < 4; ++c)
            {
                instance.world_to_object[r * 4 + c] = inverse.m[c * 4 + r];
            }
        }
        float scale = std::numeric_limits<float>::max();
        for (std::size_t c = 0; c < 3; ++c)
        {
            const math::vec3 axis{world.m[c * 4 + 0], world.m[c * 4 + 1], world.m[c * 4 + 2]};
            scale = std::min(scale, math::length(axis));
        }
        instance.scale = scale;
        instance.record = record;
        return instance;
    }

    core::math::aabb distance_field_world_bounds(const assets::mesh_distance_field& field,
                                                 const core::math::mat4& world) noexcept
    {
        return math::transform(field.grid_bounds(), world);
    }

    distance_field_atlas::distance_field_atlas(gpu::device& device, uint32_t brick_capacity)
        : m_device(&device), m_brick_capacity(std::max(brick_capacity, 1u)),
          m_table_capacity(m_brick_capacity * tables_per_brick), m_brick_ranges(m_brick_capacity),
          m_table_ranges(m_table_capacity)
    {
        m_bricks = make_storage(device,
                                static_cast<std::size_t>(m_brick_capacity) * assets::distance_field_brick_size,
                                "distance field bricks");
        m_tables = make_storage(
            device, static_cast<std::size_t>(m_table_capacity) * sizeof(uint32_t), "distance field tables");
        m_records = make_storage(device, max_records * sizeof(gpu_distance_field_record), "distance field records");
        m_free_records.reserve(max_records);
        for (uint32_t record = max_records; record > 0; --record)
        {
            m_free_records.push_back(record - 1);
        }
    }

    distance_field_atlas::~distance_field_atlas()
    {
        for (gpu::buffer buffer : {m_bricks, m_tables, m_records})
        {
            if (buffer.valid())
            {
                m_device->destroy(buffer);
            }
        }
    }

    bool distance_field_atlas::valid() const noexcept
    {
        return m_bricks.valid() && m_tables.valid() && m_records.valid();
    }

    std::size_t distance_field_atlas::memory_bytes() const noexcept
    {
        return static_cast<std::size_t>(m_brick_capacity) * assets::distance_field_brick_size +
               static_cast<std::size_t>(m_table_capacity) * sizeof(uint32_t) +
               max_records * sizeof(gpu_distance_field_record);
    }

    void distance_field_atlas::release(entry& placed)
    {
        if (placed.bricks.has_value())
        {
            m_brick_ranges.free(*placed.bricks);
            m_used_bricks -= placed.bricks->size;
            placed.bricks.reset();
        }
        if (placed.table.has_value())
        {
            m_table_ranges.free(*placed.table);
            placed.table.reset();
        }
        m_free_records.push_back(placed.record);
    }

    std::optional<uint32_t> distance_field_atlas::place(const std::shared_ptr<const mesh_asset>& mesh)
    {
        if (mesh == nullptr || mesh->distance_field == nullptr || !valid())
        {
            return std::nullopt;
        }
        const assets::mesh_distance_field& field = *mesh->distance_field;
        if (const auto found = m_entries.find(mesh.get()); found != m_entries.end())
        {
            // A mesh that went may share an address with one that came
            // before the atlas collected it.
            if (found->second.field == &field && !found->second.mesh.expired())
            {
                return found->second.record;
            }
            release(found->second);
            m_entries.erase(found);
        }
        if (field.empty() || m_free_records.empty())
        {
            return std::nullopt;
        }
        const uint32_t kept = field.kept_bricks();
        std::optional<range_allocator::range> bricks;
        if (kept != 0)
        {
            bricks = m_brick_ranges.allocate(kept);
        }
        const std::optional<range_allocator::range> table = m_table_ranges.allocate(field.brick_table.size());
        if ((kept != 0 && !bricks.has_value()) || !table.has_value())
        {
            if (bricks.has_value())
            {
                m_brick_ranges.free(*bricks);
            }
            if (table.has_value())
            {
                m_table_ranges.free(*table);
            }
            if (!m_warned)
            {
                LOG_WRN("distance field atlas: '%s' needs %u bricks and %zu table entries past the atlas's %u bricks; "
                        "it adds nothing to the global distance field (graphics.distance_field_bricks)",
                        mesh->key.c_str(),
                        kept,
                        field.brick_table.size(),
                        m_brick_capacity);
                m_warned = true;
            }
            return std::nullopt;
        }

        entry placed{};
        placed.mesh = mesh;
        placed.field = &field;
        placed.bricks = bricks;
        placed.table = table;
        placed.record = m_free_records.back();
        m_free_records.pop_back();
        const auto first_slot = static_cast<uint32_t>(bricks.has_value() ? bricks->offset : 0);
        if (kept != 0)
        {
            m_device->write_buffer(m_bricks,
                                   field.samples.data(),
                                   field.samples.size(),
                                   static_cast<std::size_t>(first_slot) * assets::distance_field_brick_size);
            m_used_bricks += kept;
        }
        const std::vector<uint32_t> entries = place_brick_table(field, first_slot);
        m_device->write_buffer(
            m_tables, entries.data(), entries.size() * sizeof(uint32_t), table->offset * sizeof(uint32_t));
        const gpu_distance_field_record record =
            pack_distance_field_record(field, static_cast<uint32_t>(table->offset));
        m_device->write_buffer(m_records, &record, sizeof(record), placed.record * sizeof(gpu_distance_field_record));
        const uint32_t index = placed.record;
        m_entries.emplace(mesh.get(), std::move(placed));
        return index;
    }

    void distance_field_atlas::collect()
    {
        for (auto it = m_entries.begin(); it != m_entries.end();)
        {
            if (it->second.mesh.expired())
            {
                release(it->second);
                it = m_entries.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
} // namespace rendering_engine
