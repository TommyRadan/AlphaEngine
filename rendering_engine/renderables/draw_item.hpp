// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>
#include <span>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    struct material;

    // The render queue a draw item's @ref draw_item::sort_key buckets it
    // into: opaque draws sort front-to-back so the depth test rejects
    // hidden fragments early; transmissive draws, the surfaces that read
    // the copy of the opaque scene colour (@ref material::reads_scene_color),
    // follow them, grouped by state as the opaque ones are, once the scene
    // pass has copied what the opaque queue drew; transparent draws sort
    // back-to-front so blending composites in the right order, and
    // order-independent ones sort by state like the opaque. The values
    // occupy the top byte of the sort key, leaving room to add more queues
    // later without reshuffling the ones that exist.
    enum class render_queue : uint8_t
    {
        opaque = 0,
        transmissive = 1,
        transparent = 2,
        // Transparent surfaces that blend order-independently
        // (@ref material::draws_order_independent), which the scene pass
        // hands the order-independent transparency pass.
        order_independent = 3,
    };

    // The largest material rank @ref make_sort_key keeps apart: a rank
    // above it shares the last value, which only costs batching.
    inline constexpr uint32_t max_material_rank = 0xFFFFu;

    // Packs @p queue, the item's @p view_depth (view-space depth — camera-
    // forward positive — to its world bounds centre, or 0 for a draw with
    // no bounds), its @p pipeline_id and its @p material_rank (the
    // material instance's place in the frame, see @ref draw_sort_entry)
    // into the 64-bit key a pass sorts draw items by. A negative depth
    // (behind the camera) is clamped to 0 first; the depth float's raw bit
    // pattern then orders the same as the float, so a plain ascending sort
    // over the whole key gives each queue the order it wants:
    //
    // - opaque and transmissive: [63:56] the queue, [55:32] the pipeline id (24 bits),
    //   [31:16] the material rank, [15:0] a coarse depth bucket (the top
    //   16 bits of the depth float: its exponent and 7 mantissa bits, a
    //   bucket under 1% of the depth wide). State comes first, so draws
    //   sharing a pipeline and a material run together and the pass binds
    //   each once; within a run they go front-to-back by bucket, which
    //   keeps most of the early-Z rejection.
    // - transparent: [63:56] the queue, [55:24] the full depth bits,
    //   complemented so they fall with depth, [23:0] the pipeline id.
    //   Depth comes first and draws go back-to-front, the order blending
    //   needs; the material rank does not reach the key and only breaks
    //   ties (see @ref sort_draw_entries).
    // - order_independent: keyed as the opaque queue is, by state, since
    //   its blend does not depend on the order.
    //
    // The opaque queue sorts before the transmissive one, both before the
    // transparent one, and that before the order-independent one, whatever
    // the rest.
    inline uint64_t
    make_sort_key(render_queue queue, float view_depth, uint64_t pipeline_id, uint32_t material_rank) noexcept
    {
        const float clamped_depth = view_depth > 0.0f ? view_depth : 0.0f;
        const uint32_t depth_bits = std::bit_cast<uint32_t>(clamped_depth);
        const uint64_t queue_bits = uint64_t{static_cast<uint8_t>(queue)} << 56;
        if (queue == render_queue::transparent)
        {
            const uint32_t inverted_depth_bits = ~depth_bits;
            return queue_bits | (uint64_t{inverted_depth_bits} << 24) | (pipeline_id & 0xFFFFFFu);
        }
        const uint64_t rank = std::min(material_rank, max_material_rank);
        return queue_bits | ((pipeline_id & 0xFFFFFFu) << 32) | (rank << 16) | (depth_bits >> 16);
    }

    // The queue @p key, a key @ref make_sort_key packed, buckets its item into.
    inline render_queue sort_key_queue(uint64_t key) noexcept
    {
        return static_cast<render_queue>(key >> 56);
    }

    // One item of a list a pass sorts: the item's @ref make_sort_key key,
    // the rank of its material instance (the order in which the pass first
    // met each instance this frame, so it follows the submission order and
    // not heap addresses) and the item's index in the unsorted list. A pass
    // sorts these small entries instead of whole @ref draw_item records,
    // then gathers the items in the sorted order.
    struct draw_sort_entry
    {
        uint64_t key{0};
        uint32_t material_rank{0};
        uint32_t index{0};
    };

    // Sorts @p entries by key, then material rank, then index. The order is
    // total, so the result does not depend on the sort's stability or on
    // where anything lives in memory: equal keys draw the same material's
    // items together, in submission order.
    inline void sort_draw_entries(std::span<draw_sort_entry> entries)
    {
        std::sort(entries.begin(),
                  entries.end(),
                  [](const draw_sort_entry& a, const draw_sort_entry& b)
                  {
                      if (a.key != b.key)
                      {
                          return a.key < b.key;
                      }
                      if (a.material_rank != b.material_rank)
                      {
                          return a.material_rank < b.material_rank;
                      }
                      return a.index < b.index;
                  });
    }

    // One draw the pass can dispatch. The renderer fills this struct from a
    // mesh proxy (@ref mesh_draw_builder) or a UI proxy's quad group
    // (@ref ui_draw_builder); a pass that cares about draw order (the
    // scene pass) fills @ref sort_key from it afterwards, sorts the
    // collected items by that key (see @ref sort_draw_entries), then walks
    // them, issuing @c set_pipeline only when the pipeline changes and
    // rebinding the per-material group only when the instance changes
    // (see @ref draw_state_tracker); the ui pass walks its items in paint
    // order without sorting, and the debug pass sorts by pipeline and
    // material instance directly. An invalid @ref index_buffer means non-indexed
    // draw — the pass calls @c draw(vertex_count) instead of
    // @c draw_indexed(index_count).
    //
    // @ref mirrored is set by whoever fills the item when its model matrix
    // has a negative determinant (see @ref is_mirrored): the transform
    // reverses every triangle's winding, so the pass draws the item with
    // @c mat->pipeline(true), the same variant with a clockwise front
    // face, and the mesh's outside stays visible.
    //
    // A valid @ref indirect_buffer turns the indexed draw into an
    // indexed *indirect* draw: the pass binds the index buffer and
    // calls @c draw_indexed_indirect, sourcing the index count and the
    // instance count from the buffer's @c DrawElementsIndirectCommand
    // record instead of from @ref index_count. This is how
    // @ref instanced_mesh emits a single instanced draw over shared
    // geometry; only the index path supports it.
    //
    // A valid @ref instance_buffer is bound to vertex slot 1 as the
    // per-instance stream (one record per instanced draw copy, stepped
    // by the pipeline's per-instance vertex layout); @ref instance_stride
    // is its record size. Used together with @ref indirect_buffer by an
    // instanced mesh proxy (see @ref instanced_mesh).
    //
    // @ref draw_index, unless @ref no_draw_index, is the index of the
    // draw's record in the frame's draw-data buffer (see draw_data.hpp):
    // the pass pushes it right before the draw as push constants, and the
    // shader reads the model matrix, the normal matrix, the previous
    // model matrix and the joint palettes from that record.
    //
    // @ref per_draw_bind_group, when valid, is bound at the material's
    // per-draw slot: the frame's draw-data group for a mesh draw, a UI
    // quad group's texture group for a UI draw. @ref bind_per_draw records
    // the push and the group.
    //
    // @ref first_index and @ref vertex_offset address a sub-range of the
    // bound geometry, so several meshes can live in one vertex / index
    // buffer: an indexed draw reads @ref index_count indices from
    // @ref first_index and adds @ref vertex_offset (the base vertex) to
    // each; a non-indexed draw reads @ref vertex_count vertices from
    // vertex @ref vertex_offset, which must then not be negative. Both are
    // ignored by the indirect path, whose record carries its own.
    struct draw_item
    {
        material* mat{nullptr};
        gpu::buffer vertex_buffer{};
        gpu::buffer index_buffer{};
        gpu::buffer indirect_buffer{};
        gpu::buffer instance_buffer{};
        gpu::bind_group per_draw_bind_group{};
        // The index of the draw's record the pass pushes, or none; see
        // above.
        uint32_t draw_index{std::numeric_limits<uint32_t>::max()};
        uint32_t vertex_count{0};
        uint32_t index_count{0};
        uint32_t vertex_stride{0};
        uint32_t instance_stride{0};
        // Instances drawn by this item: what a direct draw is issued with,
        // 1 for ordinary draws. An indirect draw takes its count from the
        // command record instead; whoever fills the item mirrors that count
        // here so render-stats accounting matches what the GPU draws.
        uint32_t instance_count{1};
        gpu::index_format index_format{gpu::index_format::uint32};
        uint32_t first_index{0};
        int32_t vertex_offset{0};
        // Whether the model matrix flips handedness; see above.
        bool mirrored{false};
        // Whether the index range is a wireframe's edges as a line list,
        // two indices per edge, six per triangle of the geometry
        // (wireframe_edges.hpp), which the material's edges twin draws
        // (material::pipeline's @c edges).
        bool wireframe_edges{false};

        // Sort key a pass computes for this item with @ref make_sort_key
        // once every field above is filled: the render queue, the pipeline
        // id, the material rank and a depth term packed into one 64-bit
        // word, so one ascending sort orders a frame's items. Zero until
        // such a pass fills it; the ui and debug passes leave it at that.
        uint64_t sort_key{0};
    };
} // namespace rendering_engine
