// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file distance_field_atlas.hpp
 * @brief The mesh distance fields on the GPU: every field the global
 *        distance field is composed from, its bricks in one pool.
 *
 * A mesh's field (@c assets::mesh_distance_field) goes into three storage
 * buffers the first time an instance of it is composed
 * (@ref distance_field_atlas::place): its kept bricks into the **brick
 * pool**, 512 bytes each, four 8-bit samples to a word; its brick table into
 * the **tables**, a kept brick's entry rewritten to its slot in the pool
 * (@ref place_brick_table); and its grid into a **record**
 * (@ref gpu_distance_field_record). The pool and the tables are shared out
 * by range (@c resources/range_allocator.hpp); a field that does not fit is
 * left out, with a warning, and its mesh adds nothing to the global field.
 * The atlas holds the mesh weakly and lets its field go the first update
 * after the mesh goes (@ref distance_field_atlas::collect).
 *
 * A placed instance of a mesh is a @ref gpu_distance_field_instance: the
 * inverse of its world matrix, which takes a world point to its mesh's
 * space, the record of its mesh's field and its least scale, which takes a
 * distance in the mesh's space to one in the world that is never more than
 * the true distance, however the matrix stretches it. The kernels read them
 * through @c shaders/include/mesh_distance_field.hlsli.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <assets/mesh_distance_field.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/resources/range_allocator.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    struct mesh_asset;

    /** @brief A field's grid as the kernels read it, std430: 48 bytes. */
    struct gpu_distance_field_record
    {
        std::array<float, 3> origin{};
        float voxel_size{0.0f};
        std::array<uint32_t, 3> bricks{};
        float band{0.0f};
        /** @brief Where its brick table starts in the tables. */
        uint32_t table{0};
        std::array<uint32_t, 3> pad{};
    };
    static_assert(sizeof(gpu_distance_field_record) == 48, "a record mirrors the kernels' std430 struct");

    /** @brief A placed instance of a field as the kernels read it, std430: 64 bytes. */
    struct gpu_distance_field_instance
    {
        /** @brief The first three rows of the inverse of the instance's world matrix. */
        std::array<float, 12> world_to_object{};
        /** @brief The least length of the world matrix's axes. */
        float scale{1.0f};
        /** @brief The record of its mesh's field. */
        uint32_t record{0};
        /** @brief Its proxy's handle index plus one, which the field's cells it is nearest to name; 0 for none. */
        uint32_t proxy{0};
        uint32_t pad{0};
    };
    static_assert(sizeof(gpu_distance_field_instance) == 64, "an instance mirrors the kernels' std430 struct");

    /** @brief @p field's record, its brick table at @p table. */
    ALPHA_API gpu_distance_field_record pack_distance_field_record(const assets::mesh_distance_field& field,
                                                                   uint32_t table) noexcept;

    /**
     * @brief @p field's brick table as the kernels read it: a kept brick's
     *        entry its slot in the pool, counted from @p first_slot, a
     *        uniform brick's as it is.
     */
    ALPHA_API std::vector<uint32_t> place_brick_table(const assets::mesh_distance_field& field, uint32_t first_slot);

    /** @brief An instance placed by @p world of the field whose record is @p record. */
    ALPHA_API gpu_distance_field_instance pack_distance_field_instance(const core::math::mat4& world,
                                                                       uint32_t record) noexcept;

    /** @brief The world box @p field covers when placed by @p world. */
    ALPHA_API core::math::aabb distance_field_world_bounds(const assets::mesh_distance_field& field,
                                                           const core::math::mat4& world) noexcept;

    /** @brief The mesh distance fields on the GPU; see the file comment. */
    class ALPHA_API distance_field_atlas
    {
    public:
        /** @brief The records the atlas holds at most. */
        static constexpr uint32_t max_records = 4096;

        /** @brief An atlas on @p device whose pool holds @p brick_capacity bricks. */
        distance_field_atlas(gpu::device& device, uint32_t brick_capacity);
        ~distance_field_atlas();

        distance_field_atlas(const distance_field_atlas&) = delete;
        distance_field_atlas& operator=(const distance_field_atlas&) = delete;

        /** @brief Whether the buffers were made. */
        bool valid() const noexcept;

        /**
         * @brief The record of @p mesh's field, placed the first time it is
         *        asked for (or again when the mesh's field changed);
         *        @c std::nullopt for a mesh without a field or a field that
         *        does not fit.
         */
        std::optional<uint32_t> place(const std::shared_ptr<const mesh_asset>& mesh);

        /** @brief Lets go of the fields of meshes that are gone. */
        void collect();

        gpu::buffer bricks() const noexcept
        {
            return m_bricks;
        }

        gpu::buffer tables() const noexcept
        {
            return m_tables;
        }

        gpu::buffer records() const noexcept
        {
            return m_records;
        }

        /** @brief The fields the atlas holds. */
        uint32_t fields() const noexcept
        {
            return static_cast<uint32_t>(m_entries.size());
        }

        /** @brief The pool's bricks in use. */
        uint64_t used_bricks() const noexcept
        {
            return m_used_bricks;
        }

        /** @brief The bytes of the atlas's buffers. */
        std::size_t memory_bytes() const noexcept;

    private:
        struct entry
        {
            std::weak_ptr<const mesh_asset> mesh;
            const assets::mesh_distance_field* field{nullptr};
            std::optional<range_allocator::range> bricks;
            std::optional<range_allocator::range> table;
            uint32_t record{0};
        };

        void release(entry& placed);

        gpu::device* m_device{nullptr};
        uint32_t m_brick_capacity{0};
        uint32_t m_table_capacity{0};
        gpu::buffer m_bricks{};
        gpu::buffer m_tables{};
        gpu::buffer m_records{};
        range_allocator m_brick_ranges;
        range_allocator m_table_ranges;
        std::vector<uint32_t> m_free_records;
        uint64_t m_used_bricks{0};
        bool m_warned{false};
        std::unordered_map<const mesh_asset*, entry> m_entries;
    };
} // namespace rendering_engine
