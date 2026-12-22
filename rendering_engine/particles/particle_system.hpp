// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file particle_system.hpp
 * @brief The renderer's GPU particles: the buffer every playing effect's
 *        particles live in, their simulation on the GPU, and each view's
 *        culling, sorting and drawing of them.
 *
 * @par A frame
 * Before any view records, @ref particle_system::update hands the render
 * world's particle proxies to the @ref particle_pool, which places each
 * effect's emitters in the particle buffer and packs the frame's emitter
 * records, block list, sort chunks and curves, and uploads them. Then:
 *
 * - the particle simulation pass (@ref particle_simulation_pass, at the
 *   head of the scene stage) dispatches @c passes/particle_simulate.hlsl
 *   once a frame, in the first view that runs it: a workgroup per block of
 *   @ref particle_block_size particles spawns this frame's particles on
 *   the slots at each ring's head and moves every live one on by the
 *   frame. It binds buffers alone and reads nothing an earlier pass of the
 *   frame writes, so while async compute is on it runs on the async
 *   compute queue, overlapping the shadow passes and the depth pre-pass,
 *   and the particle pass waits for it. Its block counts of live particles
 *   are copied to a read-back buffer of the frame slot, which
 *   @ref particle_stats::alive reports once the slot comes round.
 * - the particle field collision pass (@ref particle_field_collision_pass,
 *   right before the particle pass, on the graphics queue, since it reads
 *   the global distance field the frame composes there) dispatches
 *   @c passes/particle_field_collision.hlsl in the same view on a frame
 *   with a ready field and an emitter that collides with it, bouncing that
 *   emitter's particles off the field (particle_field_collision.hpp).
 * - the particle pass (@ref particle_pass, after the sky and the clouds)
 *   culls each view's particles against its frustum (@c particle_cull.hlsl,
 *   which counts a block's drawn particles, then @c particle_scan.hlsl, a
 *   workgroup per emitter, which numbers the blocks and writes the
 *   emitter's indexed-indirect draw, then @c particle_cull.hlsl again with
 *   @c PARTICLE_SCATTER, which writes each drawn particle's entry), sorts
 *   the entries of every sorted emitter back to front
 *   (@c particle_sort.hlsl, the steps of @ref plan_particle_sort), and
 *   draws every emitter through its indirect record
 *   (@c particle_draw.hlsl, a pipeline per blend mode, and per mesh
 *   format and blend mode for a mesh emitter) over the scene colour,
 *   without a depth attachment: the fragment stage reads the scene depth
 *   (reversed, view_depth.hpp) for the soft fade and the depth test. In the frame's primary view it
 *   then keeps a coarse grid of the scene depth
 *   (@c particle_depth.hlsl), which the next frame's simulation bounces
 *   particles off.
 *
 * The scratch the views cull into (the block counts and offsets, the
 * entries, the indirect draws) is shared by every view: the views record
 * one after another on the graphics queue, so a view's draws are done
 * with it before the next view's culling writes it again.
 *
 * A device without compute or indirect draws keeps no particles: the
 * passes record nothing and the statistics count the effects alone.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/particles/packed_particles.hpp>
#include <rendering_engine/particles/particle_pool.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/render_stats.hpp>
#include <rendering_engine/wind/wind_field.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct render_world;
    struct frame_context;

    /** @brief Cells across and down of the coarse scene depth particles collide with. */
    inline constexpr uint32_t particle_collision_width = 320;
    inline constexpr uint32_t particle_collision_height = 180;

    /** @brief See the file comment. */
    struct ALPHA_API particle_system
    {
        /**
         * @brief A system of @p budget particles (rounded down to whole
         *        blocks) on @p device, which must outlive it, drawing with
         *        the scene pass's per-frame layout @p frame_layout at slot 0.
         */
        particle_system(gpu::device& device, gpu::bind_group_layout frame_layout, uint32_t budget);
        ~particle_system();

        particle_system(const particle_system&) = delete;
        particle_system& operator=(const particle_system&) = delete;

        /** @brief Whether the device runs the particles: compute and indirect draws. */
        bool supported() const noexcept
        {
            return m_supported;
        }

        /**
         * @brief Places @p world's particle effects, packs and uploads the
         *        frame's tables and reads back the statistics of the frame
         *        that last used this frame slot. Call once a frame, before
         *        any view records.
         */
        void update(const render_world& world);

        /**
         * @brief Render space moved by @p shift (render_world::take_origin_shift):
         *        the next simulation takes it off every live particle in
         *        world space, and the kept collision depth follows it.
         */
        void shift_origin(const core::math::vec3& shift);

        /** @brief This frame's statistics (see @ref particle_stats). */
        const particle_stats& stats() const noexcept
        {
            return m_stats;
        }

        /** @brief The frame's tables, as @ref update packed them. */
        const particle_frame& frame() const noexcept
        {
            return m_frame;
        }

        /**
         * @brief Whether the view being prepared simulates the frame's
         *        particles: true for the first view that asks in a frame
         *        with emitters to move, which then records
         *        @ref record_simulation. @p wind is the scene's wind in the
         *        view's render space (frame_context::wind), which the
         *        emitters with a share of it follow.
         */
        bool begin_simulation(uint64_t frame_index,
                              const global_distance_field_data* field = nullptr,
                              const wind_block& wind = {});

        /** @brief Records the frame's simulation and the copy of its live counts. */
        void record_simulation(gpu::command_encoder& encoder);

        /**
         * @brief Whether the view being prepared bounces the frame's
         *        particles off the global distance field: true once a frame,
         *        in the view that simulated them, when @ref begin_simulation
         *        was handed a field with a ready level and an emitter of the
         *        frame collides with it
         *        (@c assets::particle_collision_mode::distance_field), which
         *        then records @ref record_field_collision. The simulation
         *        leaves those emitters' collisions to it, and collides them
         *        with the depth on a frame it does not run.
         */
        bool begin_field_collision(uint64_t frame_index);

        /** @brief Records the frame's collision with the distance field (particle_field_collision.hpp). */
        void record_field_collision(gpu::command_encoder& encoder);

        /**
         * @brief Prepares the view @p ctx describes: whether it draws
         *        particles (a camera, a scene pass's view, emitters to
         *        draw, and not a reflection probe's capture), and if so its
         *        parameters, its bind groups and its sort. Call from the
         *        particle pass's @c prepare.
         */
        bool prepare_view(const frame_context& ctx);

        /** @brief Records what @ref prepare_view prepared. */
        void record_view(gpu::command_encoder& encoder);

    private:
        struct readback_slot
        {
            gpu::buffer buffer{};
            uint32_t capacity{0};
            uint32_t count{0};
        };

        struct cached_group
        {
            gpu::bind_group group{};
            uint64_t generation{0};
            uint64_t last_frame{0};
        };

        struct mesh_pipeline_key
        {
            uint32_t format{0};
            uint32_t blend{0};

            bool operator==(const mesh_pipeline_key&) const = default;
        };

        // The groups that bind a texture: the draws' set 1 and the depth
        // copy's, by the scene depth they read, and the draws' set 2, by
        // their texture.
        enum class group_kind
        {
            draw,
            depth,
            texture,
        };

        void create_pipelines();
        void release();
        // Makes @p buffer anew, of the next power of two of @p needed
        // elements, when it holds fewer; returns whether it did.
        bool grow(gpu::buffer& buffer,
                  uint32_t& capacity,
                  size_t needed,
                  size_t element,
                  gpu::buffer_usage usage,
                  bool dynamic,
                  const char* name);
        void rebuild_groups();
        gpu::bind_group cached(group_kind kind, gpu::texture texture);
        gpu::pipeline mesh_pipeline(const particle_draw& draw);
        void prune(std::unordered_map<uint64_t, cached_group>& cache);

        gpu::device* m_device{nullptr};
        bool m_supported{false};
        particle_pool m_pool;
        particle_frame m_frame;
        particle_stats m_stats{};
        std::vector<particle_sort_step> m_sort;
        uint64_t m_frame_counter{0};
        uint64_t m_simulated_frame{~uint64_t{0}};
        // Bumped whenever a buffer the groups bind is made anew.
        uint64_t m_generation{1};

        // The particles, and the collision depth the simulation reads.
        gpu::buffer m_particles{};
        gpu::buffer m_collision{};
        bool m_collision_valid{false};
        core::math::mat4 m_collision_view_projection{1.0f};
        // What shift_origin gathered since the last simulation.
        core::math::vec3 m_origin_shift{};
        core::math::mat4 m_collision_inverse_view_projection{1.0f};

        // The frame's tables (dynamic data, written by update) and the
        // buffers the kernels write, each grown to the next power of two.
        gpu::buffer m_emitters{};
        gpu::buffer m_blocks{};
        gpu::buffer m_curves{};
        gpu::buffer m_sort_chunks{};
        gpu::buffer m_alive{};
        gpu::buffer m_block_counts{};
        gpu::buffer m_block_offsets{};
        gpu::buffer m_args{};
        gpu::buffer m_entries{};
        uint32_t m_emitters_capacity{0};
        uint32_t m_blocks_capacity{0};
        uint32_t m_curves_capacity{0};
        uint32_t m_sort_chunks_capacity{0};
        uint32_t m_block_buffers_capacity{0};
        uint32_t m_args_capacity{0};
        std::vector<readback_slot> m_readback;
        std::vector<uint32_t> m_readback_scratch;

        // The quad's six indices, and the texture an untextured emitter binds.
        gpu::buffer m_quad_indices{};
        gpu::texture m_white{};

        // The kernels: their layouts (the simulation's, the views', the
        // depth copy's), groups and pipelines.
        gpu::bind_group_layout m_simulate_layout{};
        gpu::bind_group_layout m_view_layout{};
        gpu::bind_group_layout m_depth_layout{};
        gpu::bind_group m_simulate_group{};
        gpu::bind_group m_view_group{};
        gpu::shader_module m_simulate_shader{};
        gpu::shader_module m_count_shader{};
        gpu::shader_module m_scan_shader{};
        gpu::shader_module m_scatter_shader{};
        gpu::shader_module m_sort_shader{};
        gpu::shader_module m_depth_shader{};
        gpu::pipeline m_simulate_pipeline{};
        gpu::pipeline m_count_pipeline{};
        gpu::pipeline m_scan_pipeline{};
        gpu::pipeline m_scatter_pipeline{};
        gpu::pipeline m_sort_pipeline{};
        gpu::pipeline m_depth_pipeline{};

        // The draw: its layouts (set 1, the particles and the scene depth;
        // set 2, the texture), its shaders, a pipeline per blend mode, and
        // a pipeline per mesh format and blend mode, made as a mesh emitter
        // first needs one.
        gpu::bind_group_layout m_frame_layout{};
        gpu::bind_group_layout m_draw_layout{};
        gpu::bind_group_layout m_texture_layout{};
        gpu::shader_module m_draw_vertex_shader{};
        gpu::shader_module m_draw_mesh_vertex_shader{};
        gpu::shader_module m_draw_fragment_shader{};
        std::array<gpu::pipeline, 3> m_draw_pipelines{};
        std::vector<std::pair<mesh_pipeline_key, gpu::pipeline>> m_mesh_pipelines;

        // The cached groups of each kind (see group_kind), keyed by the
        // texture they bind; each dropped a few frames after its last use.
        std::unordered_map<uint64_t, cached_group> m_draw_groups;
        std::unordered_map<uint64_t, cached_group> m_depth_groups;
        std::unordered_map<uint64_t, cached_group> m_texture_groups;

        // What prepare_view prepared for record_view.
        struct view_plan
        {
            bool draws{false};
            bool copies_depth{false};
            gpu::render_target target{};
            gpu::bind_group frame_group{};
            std::array<uint32_t, scene_frame_block_count> frame_offsets{};
            gpu::bind_group draw_group{};
            gpu::bind_group depth_group{};
            uint32_t params_offset{0};
            std::vector<uint32_t> sort_offsets;
            std::vector<gpu::bind_group> texture_groups;
            std::vector<gpu::pipeline> pipelines;
        };
        view_plan m_view;
        // Where the frame's parameters and its wind lie in the upload buffer.
        std::array<uint32_t, 2> m_simulate_offsets{};

        // The collision with the distance field: its kernel, its group over
        // the field's levels (made again when they or the buffers change),
        // the frame it last ran in, and the field the frame's simulation
        // was handed while it runs this frame.
        gpu::bind_group_layout m_field_layout{};
        gpu::shader_module m_field_shader{};
        gpu::pipeline m_field_pipeline{};
        gpu::bind_group m_field_group{};
        uint64_t m_field_group_generation{0};
        std::array<gpu::texture, global_distance_field_levels> m_field_levels{};
        bool m_field_collides{false};
        global_distance_field_data m_field{};
        uint64_t m_field_frame{~uint64_t{0}};
        uint32_t m_field_offset{0};
    };
} // namespace rendering_engine
