// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hair_simulation.hpp
 * @brief Strand hair stepped as guides that follow their roots and swing,
 *        the render strands carried by the guides; the CPU twin of
 *        shaders/passes/hair_simulation.hlsl, and the buffers it reads.
 *
 * **Frames.** Each guide has a frame (@ref hair_frame), the matrix from
 * the strand asset's mesh space into render space for its root: the node's
 * world matrix for hair that rides on its node, or that times the skinning
 * of the root's triangle for hair on a skinned scalp. A guide's rest shape
 * is its strand's points through its frame.
 *
 * **A step** (@ref step_hair), guide by guide, root to tip:
 * - the root goes where its frame puts it;
 * - every other point moves by its velocity, the change since the step
 *   before, less @ref hair_simulation_settings::damping of it, and by the
 *   gravity and the wind over the step;
 * - it is pulled toward its rest shape by a stiffness that eases from
 *   @ref hair_simulation_settings::root_stiffness at the root to
 *   @ref hair_simulation_settings::tip_stiffness at the tip;
 * - it is put back at its rest length from the point before it, along the
 *   line between them (follow the leader);
 * - and it is pushed out of each capsule (@ref hair_capsule) it is inside,
 *   last, so no point ends inside one; the segment to a point pushed out may
 *   then be a little longer than at rest, never shorter.
 *
 * Every guide is stepped alone, so the GPU runs one thread per guide and
 * walks its points in the same order.
 *
 * **Render strands** (@ref interpolate_hair) are their rest points moved by
 * the blend of how far each of their guides has moved from its rest shape at
 * the same share of its length (@c assets::strand_guide_weights), measured
 * in the guide's frame at its last step, then placed through the blend of
 * their guides' current frames. A strand with more or fewer points than its
 * guides follows them, and on a frame that runs no step the strands still
 * ride with their roots, keeping their last shape.
 *
 * **On the GPU** (@ref packed_hair, @ref gpu_hair_params): the guides' rest
 * points, each with its rest length from the point before it, and their
 * first point; the render strands' rest points, each with its share of its
 * strand's length, the strand it belongs to, and each strand's guides and
 * weights. The frames are written each frame.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <assets/strands.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace rendering_engine
{
    /** @brief The most capsules a hair collides with. */
    inline constexpr std::size_t max_hair_capsules = 8;

    /** @brief A capsule the strands are kept out of: the segment from @ref a to @ref b, grown by @ref radius. */
    struct hair_capsule
    {
        core::math::vec3 a{0.0f, 0.0f, 0.0f};
        core::math::vec3 b{0.0f, 0.0f, 0.0f};
        float radius{0.0f};
    };

    /** @brief How a hair moves. Positions, gravity and wind are in render space. */
    struct hair_simulation_settings
    {
        // Metres per second squared.
        core::math::vec3 gravity{0.0f, 0.0f, -9.81f};

        // An acceleration, metres per second squared, every free point takes.
        core::math::vec3 wind{0.0f, 0.0f, 0.0f};

        // The share of a point's velocity lost each step, 0 to 1.
        float damping{0.08f};

        // The share of the way to its rest shape a point is pulled each
        // step, at the root and at the tip, 0 to 1.
        float root_stiffness{0.6f};
        float tip_stiffness{0.05f};

        float time_step{1.0f / 60.0f};

        std::array<hair_capsule, max_hair_capsules> capsules{};
        uint32_t capsule_count{0};
    };

    /**
     * @brief The guides' points as the steps left them, in render space, as
     *        the step before did, and the frames the last step placed them
     *        by.
     */
    struct hair_guide_state
    {
        std::vector<core::math::vec3> positions;
        std::vector<core::math::vec3> previous;
        std::vector<core::math::mat4> frames;
    };

    /** @brief A point of mesh space through a frame. */
    ALPHA_API core::math::vec3 hair_frame_point(const core::math::mat4& frame, const core::math::vec3& point) noexcept;

    /**
     * @brief Puts every guide of @p guides at rest through its frame in
     *        @p frames (one per guide), still.
     */
    ALPHA_API void
    reset_hair(const assets::strand_set& guides, std::span<const core::math::mat4> frames, hair_guide_state& state);

    /**
     * @brief Steps every guide once (see the file comment). A state that
     *        does not hold the guides' points is reset first.
     */
    ALPHA_API void step_hair(const assets::strand_set& guides,
                             std::span<const core::math::mat4> frames,
                             const hair_simulation_settings& settings,
                             hair_guide_state& state);

    /**
     * @brief The point at share @p t, 0 to 1, of the length of the strand
     *        @p strand of a run of @p points, by index: between the two
     *        points around @p t times one less than their count.
     */
    ALPHA_API core::math::vec3 hair_strand_at(std::span<const core::math::vec3> points, float t) noexcept;

    /** @brief The frames of @p weights' guides blended by their weights. */
    ALPHA_API core::math::mat4 blend_hair_frames(const assets::strand_guide_weights& weights,
                                                 std::span<const core::math::mat4> frames) noexcept;

    /**
     * @brief Writes every render strand's points of @p asset in render
     *        space into @p out (one per render point), from the guides'
     *        current @p frames and their stepped @p state.
     */
    ALPHA_API void interpolate_hair(const assets::strand_asset& asset,
                                    std::span<const core::math::mat4> frames,
                                    const hair_guide_state& state,
                                    std::span<core::math::vec3> out);

    /**
     * @brief Writes every guide point of @p guides in render space into @p out (one per guide point): each as its
     *        guide's last step left it, carried from the guide's frame at that step into its current frame in
     *        @p frames, so between steps the guides, which the cards are drawn over, ride with their roots.
     *        A state that does not hold the guides places them at rest.
     */
    ALPHA_API void carry_hair_guides(const assets::strand_set& guides,
                                     std::span<const core::math::mat4> frames,
                                     const hair_guide_state& state,
                                     std::span<core::math::vec3> out);

    /** @brief The parameters the hair kernels read, std140. */
    struct gpu_hair_params
    {
        // xyz the gravity plus the wind, w the time step.
        core::math::vec4 acceleration;
        // x damping, y root stiffness, z tip stiffness, w the capsules.
        core::math::vec4 motion;
        // x the guides, y the render strands, z the render points.
        std::array<uint32_t, 4> counts;
        // Each capsule's two ends, w of the first its radius.
        std::array<core::math::vec4, max_hair_capsules * 2> capsules;
    };
    static_assert(sizeof(gpu_hair_params) == 304, "gpu_hair_params must match HairParams in hair_simulation.hlsl");

    /** @brief A hair's buffers that do not change from frame to frame (see the file comment). */
    struct packed_hair
    {
        // Per guide point: xyz at rest, w the rest length from the point before (0 at a root).
        std::vector<core::math::vec4> guide_rest;
        // One more than there are guides: each guide's first point.
        std::vector<uint32_t> guide_offsets;
        // Per render point: xyz at rest, w its share of its strand's length.
        std::vector<core::math::vec4> render_rest;
        // Per render point: its strand.
        std::vector<uint32_t> render_point_strands;
        // Per render strand: x to z its guides, then w a 0; the weights follow, as floats' bits.
        std::vector<std::array<uint32_t, 8>> render_weights;
    };

    /** @brief The buffers of @p asset. */
    ALPHA_API packed_hair pack_hair(const assets::strand_asset& asset);

    /** @brief The parameters of @p settings for @p asset. */
    ALPHA_API gpu_hair_params pack_hair_params(const hair_simulation_settings& settings,
                                               const assets::strand_asset& asset) noexcept;
} // namespace rendering_engine
