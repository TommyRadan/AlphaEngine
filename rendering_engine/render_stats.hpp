// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    // Per-frame scene / draw statistics, refreshed by the @ref scene_pass
    // each frame and surfaced read-only through
    // @ref renderer::get_render_stats (consumed by the debug overlay).
    //
    // The scene pass skips a mesh proxy whose layer bits share none with
    // the camera's culling mask, and frustum-culls every mesh proxy that
    // has world bounds against the camera, before taking its draw, so
    // @ref submitted + @ref culled equals @ref scene_renderables and
    // @ref draw_calls counts only what the survivors emitted. The primitive / vertex
    // counts are the geometry actually submitted to the pipeline this
    // frame, multiplied through instancing, with each draw tallied under
    // its own topology (see @ref tally_primitives). The shadow-pass
    // counters are copied from the shadow passes that ran ahead of the
    // scene pass in the same frame.
    struct render_stats
    {
        // Mesh proxies in the render world.
        uint32_t scene_renderables{0};

        // Mesh proxies whose draw was taken this frame: those whose world
        // bounds touch the camera frustum plus those with no bounds (always
        // drawn), whether or not they had anything to draw.
        uint32_t submitted{0};

        // Mesh proxies skipped this frame because their layer bits shared
        // no bit with the camera's culling mask, or their world bounds
        // fell entirely outside the camera frustum.
        uint32_t culled{0};

        // Caster / cascade pairs skipped by the directional shadow pass
        // because the caster's bounds could not reach that cascade's
        // fitted light box (a caster outside every cascade counts once
        // per cascade).
        uint32_t shadow_culled{0};

        // Caster / tile pairs skipped by the local shadow pass because the
        // caster's bounds fell outside the tile's light frustum (a caster
        // outside every tile counts once per tile).
        uint32_t local_shadow_culled{0};

        // The point and spot lights of the camera's view that cast through
        // the shadow atlas, and the shadow-casting ones that got no tile
        // (past the count the settings allow, or with no room left).
        uint32_t local_shadows{0};
        uint32_t local_shadows_dropped{0};

        // The shadow atlas's tiles rendered this frame, and those that kept
        // their depth because their light and casters stayed as they were.
        uint32_t local_shadow_tiles_rendered{0};
        uint32_t local_shadow_tiles_kept{0};

        // The point and spot lights of the camera's view (see
        // @ref view_lights): those it shades, those culled because their
        // reach lies outside its frustum, and those dropped over the local
        // light budget.
        uint32_t local_lights{0};
        uint32_t local_lights_culled{0};
        uint32_t local_lights_dropped{0};

        // Draws, and clusters of clustered draws, the scene pass's GPU
        // culling dropped (frustum, backface cone and occlusion) from the
        // opaque draws @ref submitted handed it, as read back from the
        // newest frame whose results are on the CPU, a few frames behind
        // (see @c gpu_culling::last_culled); 0 without GPU culling.
        uint32_t gpu_culled{0};

        // Triangles the draws and clusters the scene pass's GPU culling kept
        // drew, read back with @ref gpu_culled; 0 without GPU culling. The
        // opaque draws the culling took are counted in @ref triangles whole,
        // as handed to it.
        uint64_t gpu_triangles{0};

        // The instances of the instanced draws the scene pass's instance
        // culling tested on the GPU, and those it dropped (outside the view,
        // or past their draw's instance cull distance), as read back from
        // the newest frame whose results are on the CPU, a few frames
        // behind (see @c instance_culling::last_kept); 0 without it.
        uint32_t gpu_instances{0};
        uint32_t gpu_instances_culled{0};

        // Of @ref gpu_instances and @ref gpu_instances_culled, the instances
        // of GPU-animated draws (animated_instances.hpp), each tested by the
        // box its clips' poses keep within.
        uint32_t gpu_animated_instances{0};
        uint32_t gpu_animated_instances_culled{0};

        // Draw calls the scene pass issued this frame: one per direct
        // draw, and one per GPU-culled batch and phase, whatever number of
        // draws the culling kept in it.
        uint32_t draw_calls{0};

        // Pipelines the scene pass's shading walk binds this frame: one per
        // run of adjacent draws that share a pipeline, counted over the
        // serial walk (a parallel walk binds again at the start of every
        // chunk).
        uint32_t pipeline_binds{0};

        // Per-material groups the scene pass's shading walk binds this
        // frame: one per run of adjacent draws that share a pipeline and a
        // material instance, for the instances that carry a group, counted
        // over the serial walk like @ref pipeline_binds.
        uint32_t material_binds{0};

        // Total instances drawn across every draw item (a non-instanced
        // draw counts as one).
        uint32_t instances{0};

        // Triangles submitted this frame by triangle-topology draws,
        // counting instancing.
        uint64_t triangles{0};

        // Line segments submitted this frame by line-topology draws,
        // counting instancing.
        uint64_t lines{0};

        // Points submitted this frame by point-topology draws, counting
        // instancing.
        uint64_t points{0};

        // Vertices submitted to the vertex stage this frame, counting
        // instancing. For indexed draws this is the index count (vertices
        // fetched), not the unique vertex-buffer size.
        uint64_t vertices{0};
    };

    /**
     * @brief The GPU particles' statistics for a frame (see
     *        @c particles/particle_system.hpp).
     */
    struct particle_stats
    {
        // Particle effects in the render world, active or not.
        uint32_t effects{0};

        // The effects simulated and drawn this frame, and the active ones
        // that found no room in the particle budget.
        uint32_t simulated{0};
        uint32_t without_room{0};

        // The emitters simulated this frame.
        uint32_t emitters{0};

        // The particle budget, and the particles the placed effects' emitters
        // hold of it.
        uint32_t budget{0};
        uint32_t reserved{0};

        // Live particles, as read back from the newest frame whose
        // simulation is on the CPU, a few frames behind.
        uint32_t alive{0};
    };

    // Adds the primitives that @p vertices vertices assemble into under
    // @p topology to the matching counter of @p stats: three vertices per
    // triangle, two per line segment, one per point. Patch draws are not
    // tallied (the per-patch vertex count lives in the pipeline). The
    // caller multiplies instanced draws through before calling.
    inline void tally_primitives(render_stats& stats, gpu::primitive_topology topology, uint64_t vertices)
    {
        switch (topology)
        {
        case gpu::primitive_topology::triangles:
            stats.triangles += vertices / 3u;
            break;
        case gpu::primitive_topology::lines:
            stats.lines += vertices / 2u;
            break;
        case gpu::primitive_topology::points:
            stats.points += vertices;
            break;
        case gpu::primitive_topology::patches:
            break;
        }
    }
} // namespace rendering_engine
