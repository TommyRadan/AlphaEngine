// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file reflection_probes.hpp
 * @brief The device-free half of local reflection probes: how a capture is
 *        stored and looked up (octahedral mapping, box projection, the
 *        influence a probe has on a point), the probes' GPU layout, and the
 *        schedule that captures them a face per frame.
 *
 * A local reflection probe (@ref reflection_probe_proxy) captures the scene
 * around its centre and lends it to the surfaces inside its box. The
 * capture is stored as one layer of the renderer's reflection probe atlas,
 * a 2D-array texture whose every layer holds a probe's radiance in an
 * octahedral layout (@ref octahedral_encode), prefiltered per mip for a
 * roughness as the environment probe's specular cube is. A lit material
 * looks a reflection up along its direction projected onto the probe's box
 * (@ref box_project), so a room's walls reflect where they stand, and blends
 * the probes of its cluster by their @ref reflection_probe_influence over
 * the environment's. Every function here has an HLSL twin in
 * @c shaders/include/reflection_probes.hlsli.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    /// The most probes a cluster lists; a lit fragment blends at most this many.
    inline constexpr uint32_t max_reflection_probes_per_cluster = 8;

    /// The cube faces a capture is rendered in, one per frame.
    inline constexpr uint32_t reflection_probe_faces = 6;

    /**
     * @brief The texture coordinate, in [0, 1] squared, at which the
     *        octahedral layout stores unit direction @p direction: the
     *        direction's octahedron (L1-normalised) projected onto the z = 0
     *        plane, its lower half folded out over the corners.
     */
    ALPHA_API core::math::vec2 octahedral_encode(const core::math::vec3& direction) noexcept;

    /** @brief The unit direction @ref octahedral_encode stores at @p uv. */
    ALPHA_API core::math::vec3 octahedral_decode(const core::math::vec2& uv) noexcept;

    /**
     * @brief The direction from a probe's centre to where a ray leaves its
     *        box, normalised: the parallax-corrected direction a probe is
     *        sampled along for a reflection from @p local_position along
     *        @p local_direction, both in the box's space (the box centred on
     *        the origin, @p half_extents across). From a point outside the
     *        box, @p local_direction itself.
     */
    ALPHA_API core::math::vec3 box_project(const core::math::vec3& local_position,
                                           const core::math::vec3& local_direction,
                                           const core::math::vec3& half_extents) noexcept;

    /**
     * @brief How much a probe counts at @p local_position, in [0, 1]: 1
     *        deeper inside its box than @p blend_distance from every face,
     *        falling linearly to 0 at the faces, 0 outside.
     */
    ALPHA_API float reflection_probe_influence(const core::math::vec3& local_position,
                                               const core::math::vec3& half_extents,
                                               float blend_distance) noexcept;

    /**
     * @brief The transform from world space into a probe's box space for a
     *        probe at @p world: the inverse of its rotation and translation,
     *        any scale left out.
     */
    ALPHA_API core::math::mat4 reflection_probe_world_to_local(const core::math::mat4& world) noexcept;

    /**
     * @brief One probe as the light cluster pass and the lit materials read
     *        it: std430, 112 bytes, mirrored by @c ReflectionProbe in
     *        @c shaders/include/reflection_probes.hlsli.
     */
    struct gpu_reflection_probe
    {
        // World to the box's space (@ref reflection_probe_world_to_local).
        core::math::mat4 world_to_local{1.0f};
        // xyz the box's half extents, w the blend distance.
        core::math::vec4 extents{0.0f, 0.0f, 0.0f, 0.0f};
        // xyz the box's centre in world space, w the radius of the sphere
        // around the box, which the cluster pass assigns the probe by.
        core::math::vec4 bounds{0.0f, 0.0f, 0.0f, 0.0f};
        // x the intensity, y the atlas layer, zw unused.
        core::math::vec4 params{0.0f, 0.0f, 0.0f, 0.0f};
    };
    static_assert(sizeof(gpu_reflection_probe) == 112, "gpu_reflection_probe mirrors the std430 ReflectionProbe");

    /** @brief A probe ready to be blended: its proxy and the atlas layer holding its capture. */
    struct reflection_probe_entry
    {
        const reflection_probe_proxy* proxy{nullptr};
        uint32_t layer{0};
    };

    /**
     * @brief Replaces @p out with @p probes in the order a lit fragment
     *        blends them: the higher priority first and, of equal ones, the
     *        smaller box, so a room's probe wins over the building's around
     *        it; ties keep @p probes' order. Disabled probes are left out.
     */
    ALPHA_API void pack_reflection_probes(std::span<const reflection_probe_entry> probes,
                                          std::vector<gpu_reflection_probe>& out);

    /** @brief One face of one probe's capture, which the renderer renders this frame. */
    struct reflection_probe_capture
    {
        reflection_probe_proxy_handle probe{};
        // The atlas layer the probe's capture goes to.
        uint32_t layer{0};
        // The cube face rendered, in @c gpu::cube_face order.
        uint32_t face{0};

        /** @brief Whether this is the probe's last face, after which its capture is prefiltered into its layer. */
        bool last_face() const noexcept
        {
            return face + 1 == reflection_probe_faces;
        }
    };

    /** @brief What @ref reflection_probe_schedule::update reads of one probe. */
    struct reflection_probe_state
    {
        reflection_probe_proxy_handle probe{};
        uint64_t revision{0};
        bool enabled{true};
        // Whether the probe's layer takes a baked capture, never captured.
        bool baked{false};
    };

    /**
     * @brief Which probe holds which atlas layer, which are captured, and the
     *        face the renderer captures next.
     *
     * Each enabled probe takes a free layer of the atlas, the first created
     * first, and keeps it while it lives; a probe beyond the atlas's layers
     * waits for one to free up and is neither captured nor blended. A probe
     * is captured a face per frame, one probe at a time, when it first gets
     * a layer and whenever its revision moves; while it is captured again
     * its earlier capture stays in its layer, which the last face replaces.
     * A probe whose revision moves mid-capture starts over.
     *
     * A baked probe holds a layer as any other but is never captured: its
     * layer is ready once the atlas has uploaded the capture
     * (@ref baked_uploaded), whatever its revision, until it stops being
     * baked, when it is captured as usual.
     */
    class ALPHA_API reflection_probe_schedule
    {
    public:
        /** @brief A schedule over an atlas of @p layers layers. */
        explicit reflection_probe_schedule(uint32_t layers);

        /** @brief Brings the schedule up to the world's probes, @p probes. */
        void update(std::span<const reflection_probe_state> probes);

        /** @brief The face to capture this frame, or none when every probe is captured. */
        std::optional<reflection_probe_capture> next() const;

        /** @brief Marks @p capture rendered; after the last face the probe is ready. */
        void captured(const reflection_probe_capture& capture);

        /** @brief Marks baked @p probe's layer as holding its capture. */
        void baked_uploaded(reflection_probe_proxy_handle probe);

        /** @brief The layer @p probe holds, or none. */
        std::optional<uint32_t> layer_of(reflection_probe_proxy_handle probe) const noexcept;

        /** @brief Whether @p probe's layer holds a capture to blend. */
        bool ready(reflection_probe_proxy_handle probe) const noexcept;

        /** @brief The atlas's layers. */
        uint32_t layers() const noexcept
        {
            return static_cast<uint32_t>(m_layers.size());
        }

    private:
        struct slot
        {
            reflection_probe_proxy_handle probe{};
            // The revision the probe asks for, and the one its layer holds.
            uint64_t revision{0};
            uint64_t captured_revision{0};
            // Whether the layer holds a capture, and the face captured next.
            bool ready{false};
            uint32_t next_face{0};
            // The revision the capture under way started at.
            uint64_t capturing_revision{0};
            // Whether the probe takes a baked capture instead.
            bool baked{false};
        };

        // One per atlas layer; an invalid probe marks a free layer.
        std::vector<slot> m_layers;
        // The layer whose capture is under way, if any.
        std::optional<uint32_t> m_current;
    };
} // namespace rendering_engine
