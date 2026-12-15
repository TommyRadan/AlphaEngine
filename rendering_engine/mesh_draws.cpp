// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/mesh_draws.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <rendering_engine/animated_instances.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/lighting/baked_lighting.hpp>
#include <rendering_engine/materials/instanced_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace
{
    // The per-instance stream must match the stride the instanced
    // material's slot-1 vertex layout was built with.
    static_assert(sizeof(rendering_engine::mesh_instance) ==
                      rendering_engine::instanced_material::instance_buffer_stride,
                  "mesh_instance must match instanced_material::instance_buffer_stride");
} // namespace

namespace rendering_engine
{
    namespace
    {
        // Points @p record at its lightmap, or marks it drawn without one.
        void set_draw_lightmap(gpu_draw_data& record, const std::optional<baked_lighting_placement>& lightmap)
        {
            if (!lightmap.has_value())
            {
                return;
            }
            record.flags |= draw_data_flags::lightmapped;
            record.lightmap_scale_offset = lightmap->scale_offset;
            record.lightmap_page = lightmap->page;
            record.lightmap_max_level = lightmap->max_level;
            record.lightmap_uv_base = lightmap->uv_base;
            record.lightmap_fill = lightmap->fill;
        }

        // The length of @p world's longest axis: how much it grows a length
        // at most.
        float largest_scale(const core::math::mat4& world)
        {
            float largest = 0.0f;
            for (int column = 0; column < 3; ++column)
            {
                largest = std::max(largest,
                                   core::math::length(core::math::vec3{
                                       world.m[column * 4 + 0], world.m[column * 4 + 1], world.m[column * 4 + 2]}));
            }
            return largest;
        }

        // Whether @p world's three axes have lengths within a hundredth of
        // one another.
        bool scales_uniformly(const core::math::mat4& world)
        {
            const auto axis = [&world](int column)
            {
                return core::math::length(
                    core::math::vec3{world.m[column * 4 + 0], world.m[column * 4 + 1], world.m[column * 4 + 2]});
            };
            const float x = axis(0);
            const float y = axis(1);
            const float z = axis(2);
            const float largest = std::max({x, y, z});
            const float smallest = std::min({x, y, z});
            return smallest > 0.0f && largest - smallest <= largest * 0.01f;
        }
    } // namespace

    void mesh_draw_builder::build(render_world& world,
                                  gpu::device& device,
                                  const lod_view& lod,
                                  const baked_lighting* baked_lighting)
    {
        const std::span<const mesh_proxy> proxies = world.meshes();
        m_scene_draws.clear();
        m_overlay_draws.clear();
        m_joint_matrices.clear();
        m_scene_draws.reserve(proxies.size());

        // What the world changed since the last build marks those proxies'
        // records stale; every other record is kept as it is unless the
        // walk below finds another reason to rebuild it.
        const bool all_changed = world.all_meshes_changed();
        for (const mesh_proxy_handle changed : world.changed_meshes())
        {
            if (changed.index < m_resources.size() && m_resources[changed.index].generation == changed.generation)
            {
                m_resources[changed.index].record_stale = true;
            }
        }
        world.clear_changed_meshes();
        m_wireframe_edges.end_frame(device);
        const bool wireframe_lines = draws_wireframe_as_lines(device.features());

        for (std::size_t position = 0; position < proxies.size(); ++position)
        {
            const mesh_proxy_handle handle = world.mesh_at(position);
            // Mutable: uploading the instance snapshot consumes its pending
            // range.
            mesh_proxy& proxy = *world.mesh(handle);

            if (handle.index >= m_resources.size())
            {
                m_resources.resize(static_cast<std::size_t>(handle.index) + 1);
                m_records.reserve_slots(m_resources.size());
            }
            proxy_resources& resources = m_resources[handle.index];
            if (resources.generation != handle.generation)
            {
                // The slot's previous proxy is gone; its resources go with it.
                release(device, resources);
                m_morphs.release_slot(device, handle.index);
                resources = proxy_resources{};
                resources.generation = handle.generation;
            }

            const mesh_description& source = proxy.source;
            const bool skinned = source.mat != nullptr && source.mat->is_skinned();
            // Where the material's record sits, for a template that draws by
            // index; a material changes only with the description, which
            // marks the proxy changed.
            const uint32_t material_slot = source.mat != nullptr ? source.mat->record_slot() : 0u;
            const mesh_asset* geometry = source.mesh.get();

            mesh_draw& draw = (source.overlay ? m_overlay_draws : m_scene_draws).emplace_back();
            draw.layer_mask = source.layer_mask;
            draw.bounds = proxy.cull_bounds;
            draw.bounded = proxy.cull_bounded;
            draw.proxy_index = handle.index;
            draw.casts_shadow = source.casts_shadow;

            // The slot's record, rebuilt when it may have changed (see the
            // class note); a skinned one only for a draw, below, since its
            // palettes go into this frame's joint buffer.
            const uint32_t slot = handle.index;
            // Where its lightmap is this frame; the record follows it when the
            // baked lighting moved it (a page or a UV run taken again).
            const std::optional<baked_lighting_placement> lightmap =
                baked_lighting != nullptr ? baked_lighting->placement(proxy) : std::nullopt;
            const bool changed = !resources.record_built || resources.record_stale || all_changed ||
                                 (m_records.at(slot).flags & draw_data_flags::moved) != 0;
            const bool rebuild = changed || resources.lightmap != lightmap;
            resources.lightmap = lightmap;
            // A record rebuilt for its lightmap alone draws the same
            // geometry, so what caches the draw (a shadow tile) keeps it.
            draw.changed = changed;
            if (rebuild && !skinned)
            {
                const core::math::mat4& previous_world = proxy.has_history ? proxy.previous_world : proxy.world;
                gpu_draw_data record = make_draw_data(proxy.world, proxy.normal, previous_world);
                set_draw_material_slot(record, material_slot);
                set_draw_lightmap(record, lightmap);
                m_records.write(slot, record);
                resources.record_built = true;
                resources.record_stale = false;
            }

            bool drawable = proxy.visible && source.mat != nullptr && geometry != nullptr &&
                            geometry->vertex_buffer.valid() && proxy.format_ok;
            if (!drawable)
            {
                continue;
            }

            draw_item& item = draw.item;
            item.mat = source.mat;
            item.vertex_buffer = geometry->vertex_buffer;
            item.vertex_stride = geometry->vertex_stride;
            item.vertex_count = source.vertex_count.value_or(geometry->vertex_count);
            // Geometry that carries indices is drawn indexed.
            uint32_t level_first_index = 0;
            if (geometry->index_buffer.valid())
            {
                item.index_buffer = geometry->index_buffer;
                item.index_count = geometry->index_count;
                item.index_format = gpu::index_format::uint32;
                // A placed mesh with levels of detail draws the level its
                // size on screen calls for; an instanced one, whose
                // instances lie anywhere, its full level.
                // A mesh whose clusters pick their own levels on the GPU
                // (a cluster hierarchy) draws its full level here.
                const bool cluster_levels = m_cluster_culling && !geometry->cluster_hierarchy.empty() && !skinned &&
                                            geometry->morph_target_count == 0 && geometry->has_gpu_clusters();
                if (cluster_levels)
                {
                    resources.lod = 0;
                }
                if (!geometry->lods.empty() && !source.instanced && proxy.cull_bounded && !cluster_levels)
                {
                    resources.lod = select_lod(geometry->lods, proxy.cull_bounds, proxy.world, lod, resources.lod);
                    level_first_index = geometry->lods[resources.lod].first_index;
                    item.index_count = geometry->lods[resources.lod].index_count;
                }
            }
            // Where the geometry starts in those buffers: past other meshes'
            // when it lives in a mesh arena's shared ones, and then where its
            // level of detail starts in its indices.
            item.first_index = geometry->first_index + level_first_index;
            item.vertex_offset = geometry->base_vertex;

            // An instanced draw's record is a placeholder its shaders do not
            // read: its transforms travel in its per-instance stream.
            if (source.instanced)
            {
                // One indexed-indirect draw over the shared geometry: the
                // per-instance stream carries the transforms (bound to
                // vertex slot 1), the indirect record the counts.
                const mesh_indirect_args written = resources.indirect_args;
                const bool pending = proxy.instances.dirty_end > proxy.instances.dirty_begin;
                drawable =
                    geometry->index_buffer.valid() && sync_instances(device, proxy, resources, m_instance_scratch);
                draw.changed = draw.changed || pending || resources.indirect_args != written;
                if (drawable)
                {
                    draw.geometry_bounds = source.instance_bounds.value_or(geometry->bounds);
                    draw.instance_cull_distance = source.instance_cull_distance;
                    item.indirect_buffer = resources.indirect_buffer;
                    item.instance_buffer = resources.instance_buffer;
                    item.instance_stride = resources.instance_stride;
                    item.instance_count = proxy.instances.args.instance_count;
                }
            }
            else
            {
                // A mirroring placement draws with the clockwise-front-face
                // variant.
                item.mirrored = proxy.mirrored;
                // Geometry with morph targets draws its morphed stream while
                // a weight moves one; that stream starts at its first vertex.
                if (geometry->morph_target_count > 0)
                {
                    if (const gpu::buffer morphed = m_morphs.prepare(device, slot, handle.generation, proxy);
                        morphed.valid())
                    {
                        item.vertex_buffer = morphed;
                        item.vertex_offset = 0;
                    }
                }
                if (skinned)
                {
                    // Its placement, and where its palettes land in this
                    // frame's joint buffer.
                    const core::math::mat4& previous_world = proxy.has_history ? proxy.previous_world : proxy.world;
                    gpu_draw_data record = make_draw_data(proxy.world, proxy.normal, previous_world);
                    set_draw_material_slot(record, material_slot);
                    drawable = append_joints(proxy, resources, record);
                    if (drawable)
                    {
                        m_records.write(slot, record);
                        resources.record_built = true;
                        resources.record_stale = false;
                    }
                }
            }
            // A wireframe on a device that rasterizes no polygon as lines
            // draws its triangles' edges, whole, once they are written; an
            // instanced one, whose indirect record counts its triangles'
            // indices, and one without edges yet draw their triangles,
            // through the material's triangle pipeline, filled.
            draw.wireframe_edges = {};
            draw.wireframe_edge_count = 0;
            if (wireframe_lines && drawable && !source.instanced && item.index_buffer.valid() &&
                source.mat->params().wireframe)
            {
                const wireframe_edges::edges edges = m_wireframe_edges.prepare(
                    device, source.mesh, item.index_buffer, item.first_index, item.index_count);
                draw.wireframe_edges = edges.buffer;
                draw.wireframe_edge_count = edges.index_count;
            }
            // A rigid placement of the full level culls cluster by cluster.
            const bool full_level = geometry->lods.empty() || resources.lod == 0;
            const bool by_cluster = m_cluster_culling && drawable && !source.instanced && !skinned &&
                                    !draw.wireframe_edges.valid() && geometry->morph_target_count == 0 && full_level &&
                                    geometry->has_gpu_clusters();
            if (drawable && !by_cluster)
            {
                // Drawn whole: a streamed mesh is held whole for it.
                geometry->ask_whole();
            }
            if (by_cluster)
            {
                draw.cluster_buffer = geometry->arena->cluster_buffer();
                if (m_mesh_shaders && geometry->has_mesh_cluster_geometry())
                {
                    draw.cluster_geometry_buffer = geometry->arena->cluster_geometry_buffer();
                }
                draw.first_cluster = geometry->first_cluster;
                draw.cluster_count = static_cast<uint32_t>(geometry->gpu_clusters().size());
                draw.world = proxy.world;
                draw.uniform_scale = scales_uniformly(proxy.world);
                draw.world_scale = largest_scale(proxy.world);
            }
            item.draw_index = slot;
            draw.drawable = drawable;
            draw.moved = drawable && !source.instanced && (m_records.at(slot).flags & draw_data_flags::moved) != 0;
        }

        // What every proxy is drawn with this frame is the next frame's
        // previous state, drawn or not, so a proxy shown again after a while
        // hidden reports no motion from where it was hidden.
        for (std::size_t position = 0; position < proxies.size(); ++position)
        {
            advance_history(*world.mesh(world.mesh_at(position)));
        }

        // The morphed streams' weights and dispatches. A stream that could
        // not be written is not drawn: its draws bind the geometry's buffer
        // this frame, and the proxy reports a change, so a shadow tile
        // cached over the base shape is drawn again once the stream is.
        if (!m_morphs.upload(device))
        {
            LOG_WRN("morph targets: the morph pass could not be set up this frame");
            for (const morph_deformer::fallback& failed : m_morphs.fallbacks())
            {
                for (std::vector<mesh_draw>* list : {&m_scene_draws, &m_overlay_draws})
                {
                    for (mesh_draw& draw : *list)
                    {
                        if (draw.item.vertex_buffer == failed.stream)
                        {
                            draw.item.vertex_buffer = failed.source;
                            draw.item.vertex_offset = 0;
                            draw.changed = true;
                        }
                    }
                }
                if (failed.slot < m_resources.size())
                {
                    m_resources[failed.slot].record_stale = true;
                }
            }
        }

        // Every mesh draw reads its record through the one draw-data group;
        // without it nothing can be drawn this frame.
        const bool uploaded = upload_draw_data(device);
        for (std::vector<mesh_draw>* list : {&m_scene_draws, &m_overlay_draws})
        {
            for (mesh_draw& draw : *list)
            {
                draw.drawable = draw.drawable && uploaded;
                draw.item.per_draw_bind_group = draw.drawable ? m_draw_group : gpu::bind_group{};
            }
        }

        // Proxies destroyed since the last frame leave resources behind in
        // slots no live proxy names; release them.
        for (std::size_t index = 0; index < m_resources.size(); ++index)
        {
            proxy_resources& resources = m_resources[index];
            if (resources.generation == 0)
            {
                continue;
            }
            const mesh_proxy_handle handle{static_cast<uint32_t>(index), resources.generation};
            if (world.mesh(handle) == nullptr)
            {
                release(device, resources);
                resources = proxy_resources{};
                m_morphs.release_slot(device, static_cast<uint32_t>(index));
            }
        }
    }

    bool mesh_draw_builder::sync_instances(gpu::device& device,
                                           mesh_proxy& proxy,
                                           proxy_resources& resources,
                                           std::vector<core::math::vec4>& scratch)
    {
        mesh_instances& snapshot = proxy.instances;
        const auto capacity = static_cast<uint32_t>(snapshot.records.size());
        if (snapshot.args.instance_count == 0 || capacity == 0)
        {
            return false;
        }
        const bool animated = snapshot.animations.size() == snapshot.records.size();
        const uint32_t stride = animated ? animated_instance_stride : static_cast<uint32_t>(sizeof(mesh_instance));

        // A GPU-animated draw's records carry its vertex base, which a
        // vertex texture is read by: every record is written again when it
        // moves.
        uint32_t vertex_base = 0;
        if (const mesh_asset* geometry = proxy.source.mesh.get();
            animated && geometry != nullptr && device.features().vertex_index_includes_base_vertex)
        {
            vertex_base = static_cast<uint32_t>(geometry->base_vertex);
        }
        if (animated && vertex_base != resources.instance_vertex_base)
        {
            resources.instance_vertex_base = vertex_base;
            snapshot.dirty_begin = 0;
            snapshot.dirty_end = capacity;
        }

        // The per-instance stream, reallocated when the snapshot outgrew it
        // or its records changed layout; the old one is released through the
        // device, which defers the free until no frame still reads it. A
        // fresh stream holds nothing, so every record is uploaded, and a
        // later count increase never samples uninitialised storage.
        if (!resources.instance_buffer.valid() || resources.instance_capacity < capacity ||
            resources.instance_stride != stride)
        {
            if (resources.instance_buffer.valid())
            {
                device.destroy(resources.instance_buffer);
            }
            resources.instance_stride = stride;
            gpu::buffer_descriptor instance_descriptor{};
            instance_descriptor.size = static_cast<size_t>(capacity) * stride;
            // Read as a vertex stream, and as storage by the scene pass's
            // instance culling (passes/instance_culling.hpp).
            instance_descriptor.usage =
                gpu::buffer_usage_vertex | gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
            instance_descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            resources.instance_buffer = device.create_buffer(instance_descriptor);
            resources.instance_capacity = resources.instance_buffer.valid() ? capacity : 0;
            snapshot.dirty_begin = 0;
            snapshot.dirty_end = capacity;
            if (!resources.instance_buffer.valid())
            {
                return false;
            }
        }

        // The indirect record: its index-count field selects the geometry,
        // its instance-count field how many copies the one draw paints.
        if (!resources.indirect_buffer.valid())
        {
            gpu::buffer_descriptor indirect_descriptor{};
            indirect_descriptor.size = sizeof(mesh_indirect_args);
            indirect_descriptor.usage = gpu::buffer_usage_indirect | gpu::buffer_usage_copy_dst;
            indirect_descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            resources.indirect_buffer = device.create_buffer(indirect_descriptor);
            resources.indirect_written = false;
        }

        // Only the records captured since the last upload.
        if (snapshot.dirty_end > snapshot.dirty_begin)
        {
            const size_t count = snapshot.dirty_end - snapshot.dirty_begin;
            if (animated)
            {
                pack_animated_instances(snapshot.records,
                                        snapshot.animations,
                                        snapshot.dirty_begin,
                                        snapshot.dirty_end,
                                        vertex_base,
                                        scratch);
                device.write_buffer(resources.instance_buffer,
                                    scratch.data(),
                                    count * stride,
                                    static_cast<size_t>(snapshot.dirty_begin) * stride);
            }
            else
            {
                device.write_buffer(resources.instance_buffer,
                                    snapshot.records.data() + snapshot.dirty_begin,
                                    count * stride,
                                    static_cast<size_t>(snapshot.dirty_begin) * stride);
            }
            snapshot.dirty_begin = 0;
            snapshot.dirty_end = 0;
        }

        // The source's arguments address its geometry from its start; one
        // placed in a mesh arena starts at its first index and base vertex
        // in the page's buffers.
        mesh_indirect_args args = snapshot.args;
        if (const mesh_asset* geometry = proxy.source.mesh.get(); geometry != nullptr)
        {
            args.first_index += geometry->first_index;
            args.base_vertex += static_cast<uint32_t>(geometry->base_vertex);
        }

        // Rewritten whenever an argument changed: the instance count, or the
        // index range after a geometry swap (a stale one would draw the old
        // mesh's element range over the new buffers).
        if (!resources.indirect_written || resources.indirect_args != args)
        {
            device.write_buffer(resources.indirect_buffer, &args, sizeof(mesh_indirect_args), 0);
            resources.indirect_args = args;
            resources.indirect_written = true;
        }
        return true;
    }

    bool mesh_draw_builder::append_joints(const mesh_proxy& proxy, proxy_resources& resources, gpu_draw_data& record)
    {
        if (proxy.joints.empty())
        {
            // The vertex stage would index an empty palette; wait for the
            // animation to supply one.
            if (!resources.missing_joints_reported)
            {
                resources.missing_joints_reported = true;
                LOG_WRN("%s: skinned material but no joint matrices set; skipping draw", proxy.source.name);
            }
            return false;
        }

        record.first_joint = static_cast<uint32_t>(m_joint_matrices.size());
        record.previous_first_joint = record.first_joint;
        record.joint_count = static_cast<uint32_t>(proxy.joints.size());
        record.flags |= draw_data_flags::skinned;
        m_joint_matrices.insert(m_joint_matrices.end(), proxy.joints.begin(), proxy.joints.end());

        // The previous palette, when the proxy was drawn last frame with one
        // of the same size and the animation has written a new one since:
        // otherwise the skin did not move and the record repeats the current
        // palette.
        const bool previous_palette = proxy.has_history && proxy.previous_joints.size() == proxy.joints.size() &&
                                      proxy.previous_joints_revision != proxy.joints_revision;
        if (previous_palette)
        {
            record.previous_first_joint = static_cast<uint32_t>(m_joint_matrices.size());
            m_joint_matrices.insert(m_joint_matrices.end(), proxy.previous_joints.begin(), proxy.previous_joints.end());
            record.flags |= draw_data_flags::moved;
        }
        return true;
    }

    void mesh_draw_builder::advance_history(mesh_proxy& proxy)
    {
        proxy.previous_world = proxy.world;
        if (proxy.previous_joints_revision != proxy.joints_revision || !proxy.has_history)
        {
            proxy.previous_joints = proxy.joints;
            proxy.previous_joints_revision = proxy.joints_revision;
        }
        proxy.has_history = true;
    }

    bool mesh_draw_builder::upload_draw_data(gpu::device& device)
    {
        if (!m_draw_layout.valid())
        {
            m_draw_layout = device.create_bind_group_layout(draw_data_layout_descriptor());
        }

        // Grows @p buffer to hold @p wanted elements of @p element_size
        // bytes (at least one, since an empty storage buffer cannot be
        // bound), with headroom so a frame that adds a few draws does not
        // reallocate; the old buffer is released through the device, which
        // defers the free until no frame still reads it.
        const auto ensure =
            [&device](gpu::buffer& buffer, std::size_t& capacity, std::size_t wanted, std::size_t element_size)
        {
            if (buffer.valid() && capacity >= std::max<std::size_t>(wanted, 1))
            {
                return false;
            }
            if (buffer.valid())
            {
                device.destroy(buffer);
            }
            const std::size_t grown = std::max<std::size_t>({wanted + wanted / 2, capacity, 64});
            gpu::buffer_descriptor descriptor{};
            descriptor.size = grown * element_size;
            descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            buffer = device.create_buffer(descriptor);
            capacity = buffer.valid() ? grown : 0;
            return true;
        };

        const bool draws_grown =
            ensure(m_draws_buffer, m_draws_capacity, m_records.slot_count(), sizeof(gpu_draw_data));
        const bool joints_grown =
            ensure(m_joints_buffer, m_joints_capacity, m_joint_matrices.size(), joint_matrix_size);
        const bool rebuilt = draws_grown || joints_grown;
        if (!m_draws_buffer.valid() || !m_joints_buffer.valid())
        {
            return false;
        }
        if (draws_grown)
        {
            // A new buffer holds none of the records yet.
            m_records.mark_all();
        }

        if (rebuilt || !m_draw_group.valid())
        {
            if (m_draw_group.valid())
            {
                device.destroy(m_draw_group);
            }
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_draw_layout;
            gpu::binding_value draws_slot{};
            draws_slot.binding = gpu::shader_bindings::draws;
            draws_slot.kind = gpu::binding_kind::storage_buffer;
            draws_slot.buffer_value = m_draws_buffer;
            descriptor.entries.push_back(draws_slot);
            gpu::binding_value joints_slot{};
            joints_slot.binding = gpu::shader_bindings::per_draw_joints;
            joints_slot.kind = gpu::binding_kind::storage_buffer;
            joints_slot.buffer_value = m_joints_buffer;
            descriptor.entries.push_back(joints_slot);
            m_draw_group = device.create_bind_group(descriptor);
        }

        // Only the records that changed, in merged runs: a gap of a few
        // clean records is cheaper to rewrite than to split a write over.
        constexpr uint32_t merge_gap = 8;
        m_records.take_dirty_ranges(m_dirty_ranges, merge_gap);
        const std::span<const gpu_draw_data> records = m_records.records();
        for (const draw_record_table::range& dirty : m_dirty_ranges)
        {
            device.write_buffer(m_draws_buffer,
                                records.data() + dirty.begin,
                                static_cast<size_t>(dirty.end - dirty.begin) * sizeof(gpu_draw_data),
                                static_cast<size_t>(dirty.begin) * sizeof(gpu_draw_data));
        }
        if (!m_joint_matrices.empty())
        {
            device.write_buffer(
                m_joints_buffer, m_joint_matrices.data(), m_joint_matrices.size() * joint_matrix_size, 0);
        }
        return m_draw_group.valid();
    }

    void mesh_draw_builder::init(gpu::device& device)
    {
        m_morphs.init(device);
    }

    void mesh_draw_builder::record_morphs(gpu::command_encoder& encoder)
    {
        m_morphs.record(encoder);
    }

    void mesh_draw_builder::record_wireframe_edges(gpu::device& device, gpu::command_encoder& encoder)
    {
        m_wireframe_edges.record(device, encoder);
    }

    void mesh_draw_builder::release(gpu::device& device)
    {
        m_morphs.release(device);
        m_wireframe_edges.quit(device);
        for (proxy_resources& resources : m_resources)
        {
            release(device, resources);
        }
        m_resources.clear();
        m_scene_draws.clear();
        m_overlay_draws.clear();
        m_records = draw_record_table{};
        if (m_draw_group.valid())
        {
            device.destroy(m_draw_group);
            m_draw_group = {};
        }
        if (m_draw_layout.valid())
        {
            device.destroy(m_draw_layout);
            m_draw_layout = {};
        }
        if (m_draws_buffer.valid())
        {
            device.destroy(m_draws_buffer);
            m_draws_buffer = {};
            m_draws_capacity = 0;
        }
        if (m_joints_buffer.valid())
        {
            device.destroy(m_joints_buffer);
            m_joints_buffer = {};
            m_joints_capacity = 0;
        }
    }

    void mesh_draw_builder::release(gpu::device& device, proxy_resources& resources)
    {
        if (resources.indirect_buffer.valid())
        {
            device.destroy(resources.indirect_buffer);
            resources.indirect_buffer = {};
        }
        if (resources.instance_buffer.valid())
        {
            device.destroy(resources.instance_buffer);
            resources.instance_buffer = {};
        }
    }
} // namespace rendering_engine
