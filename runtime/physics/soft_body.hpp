// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file soft_body.hpp
 * @brief Soft bodies: a mesh of particles held together by constraints,
 *        simulated by the physics world (cloth, a flag, a squashy ball).
 *
 * The simulation is Jolt's soft body; nothing here names a Jolt type
 * (see physics_world.hpp). A soft body is built from a
 * @ref soft_body_mesh, the welded triangles of what it looks like at
 * rest, and moves as a @ref soft_body_settings asks.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>

namespace runtime
{
    struct node;
} // namespace runtime

namespace runtime::physics
{
    struct world;

    /**
     * @brief What a soft body is made of, at rest, in its owner's space: one
     *        particle per position, the triangles between them, and which
     *        particles are pinned or how they are skinned.
     *
     * A **skinned** mesh (@ref skinned: @ref skin_joints, @ref skin_weights
     * and @ref max_distances one per position) is driven by joints instead
     * of its owner, as cloth on a character is: its positions are the bind
     * pose that the state's joint matrices
     * (@ref soft_body_state::joint_matrices) take to the world, each
     * particle is moved as skinning moves it, and simulated within its
     * @ref max_distances of where skinning puts it; one with a max distance
     * of 0 follows the skin exactly. @ref pinned is not read for a skinned
     * mesh.
     *
     * Neighbouring triangles share their particles: a mesh whose vertices
     * are split along its UV seams or hard edges (as every mesh the engine
     * draws is) is welded first (@ref weld), or it falls apart.
     */
    struct soft_body_mesh
    {
        /** @brief Every particle's rest position. */
        std::vector<core::math::vec3> positions;
        /** @brief Three particle indices per triangle, wound counter-clockwise seen from the front. */
        std::vector<std::uint32_t> triangles;
        /**
         * @brief Non-zero for a particle that does not simulate but follows
         *        its owner, as the corner of a flag does its pole; empty pins
         *        none. One per position when set.
         */
        std::vector<std::uint8_t> pinned;
        /**
         * @brief Skinned: up to four joints moving each particle, as indices
         *        into @ref soft_body_state::joint_matrices.
         */
        std::vector<std::array<std::uint32_t, 4>> skin_joints;
        /** @brief Skinned: each particle's weights for its joints, summing to 1; a weight of 0 ends its list. */
        std::vector<std::array<float, 4>> skin_weights;
        /** @brief Skinned: how far, in metres, each particle may move from where skinning puts it; 0 follows it. */
        std::vector<float> max_distances;

        /** @brief Whether the mesh is skinned: it has a joint list, a weight list and a max distance per particle. */
        bool skinned() const noexcept
        {
            return !skin_joints.empty() && skin_joints.size() == positions.size() &&
                   skin_weights.size() == positions.size() && max_distances.size() == positions.size();
        }
    };

    /** @brief A drawn mesh's vertices welded into the particles of a @ref soft_body_mesh. */
    struct welded_mesh
    {
        soft_body_mesh mesh;
        /** @brief For each vertex of the drawn mesh, the particle it became. */
        std::vector<std::uint32_t> particle_of;
    };

    /**
     * @brief Welds the vertices of a drawn mesh that lie within
     *        @p tolerance of each other into one particle each, keeping the
     *        triangles @p indices names (three per triangle) that do not
     *        collapse; particles come in the order of the first vertex that
     *        makes each. Indices out of range drop their triangle.
     */
    ALPHA_API welded_mesh weld(std::span<const core::math::vec3> positions,
                               std::span<const std::uint32_t> indices,
                               float tolerance = 1.0e-4f);

    /** @brief The side of a mesh whose particles @ref pin_side pins. */
    enum class soft_body_pin
    {
        /** Nothing pinned: the body falls and rolls as a whole. */
        none,
        min_x,
        max_x,
        min_y,
        max_y,
        min_z,
        max_z,
    };

    /** @brief @p pin's name as a scene file writes it (@c "none", @c "min_x", ...). */
    ALPHA_API std::string_view to_string(soft_body_pin pin) noexcept;

    /**
     * @brief Pins every particle of @p mesh within @p tolerance of its
     *        extreme along the axis @p pin names (the top edge of a hanging
     *        cloth is @c max_z), leaving the others as they were; @c none
     *        pins nothing more.
     */
    ALPHA_API void pin_side(soft_body_mesh& mesh, soft_body_pin pin, float tolerance = 1.0e-3f);

    /** @brief How a soft body resists bending along the edges its triangles share. */
    enum class soft_body_bend
    {
        /** It folds freely, like thin silk. */
        none,
        /** A spring across each pair of triangles: cheap, for a mesh flat at rest. */
        distance,
        /**
         * The angle between each pair of triangles: dearer, and right for a
         * mesh curved at rest, but it can fold over and lose its shape when
         * a strong wind or a hard hit bends a light cloth sharply in one
         * step; more iterations hold it.
         */
        dihedral,
    };

    /**
     * @brief How a soft body moves. The compliances are the inverse of a
     *        stiffness (0 is rigid; cloth that stretches a little is around
     *        1e-5, one that bends easily around 1e-3).
     */
    struct soft_body_settings
    {
        /** @brief The mass of the whole body in kilograms, shared by its particles that are not pinned. */
        float mass{1.0f};
        /** @brief Compliance of the triangles' edges: how far it stretches. */
        float stretch_compliance{0.0f};
        /** @brief Compliance of the diagonals across two triangles that make a quad: how far it shears. */
        float shear_compliance{0.0f};
        /** @brief Compliance of the bend constraints (@ref bend). */
        float bend_compliance{1.0e-3f};
        soft_body_bend bend{soft_body_bend::distance};
        /**
         * @brief The pressure of the gas inside a closed mesh (Jolt's
         *        n R T, in newton metres), which inflates it like a ball; 0
         *        for none, and for cloth.
         */
        float pressure{0.0f};
        /** @brief Solver iterations per step: more holds the constraints stiffer at a higher cost. */
        std::uint32_t iterations{5};
        /** @brief Linear damping of every particle's velocity, per second. */
        float linear_damping{0.1f};
        float friction{0.2f};
        float restitution{0.0f};
        /** @brief Multiplies the world's gravity for this body. */
        float gravity_factor{1.0f};
        /** @brief How far, in metres, the particles keep from what they collide with. */
        float vertex_radius{0.01f};
        /** @brief Whether the queries hit its triangles from behind too; on for cloth. */
        bool double_sided{true};
        /** @brief Whether it sleeps once it rests; a body in the wind never does. */
        bool allow_sleeping{true};
        /**
         * @brief The wind in metres per second, in world space: each
         *        triangle is pushed along its normal by the part of the wind
         *        that meets it, so cloth flutters and billows.
         */
        core::math::vec3 wind{};
        /**
         * @brief How much of the scene's wind (@ref soft_body_state::scene_wind)
         *        blows on it besides its own @ref wind; 0 for none.
         */
        float wind_share{1.0f};
        /** @brief How hard the wind pushes: its drag coefficient times the air's density. */
        float wind_drag{1.0f};
        /** @brief How much the wind gusts, 0 (steady) to 1 (from calm to twice as strong). */
        float wind_turbulence{0.0f};
        /** @brief The collision layer of the body (see @ref collider_settings::layer). */
        std::uint32_t layer{0};
        /**
         * @brief Skinned: how far behind where skinning puts a particle,
         *        against the skinned surface's normal, the sphere that keeps
         *        it from going through what it covers starts (a cape off its
         *        wearer's back); negative for none. The sphere is
         *        @ref back_stop_radius across.
         */
        float back_stop_distance{-1.0f};
        /** @brief Skinned: the back stop sphere's radius; large, so it stands in for the surface's plane. */
        float back_stop_radius{1.0f};
    };

    /**
     * @brief Heap state of a soft body, owned by what drives it (a
     *        @c runtime::soft_body_component).
     *
     * The owner writes the mesh and the settings; the world builds the body
     * from them, moves the pinned particles with the owner's world matrix
     * (or, for a skinned mesh, skins the particles with the joint matrices)
     * before each step, and writes back where every particle is after it.
     * Main-thread only.
     */
    struct ALPHA_API soft_body_state
    {
        std::shared_ptr<const soft_body_mesh> mesh;
        soft_body_settings settings;

        /** @brief Build the body again, from the mesh at rest at its owner, at the next step. */
        bool rebuild_requested{false};

        /**
         * @brief A skinned mesh's joint matrices, written by the owner
         *        before each step: each takes the mesh's bind pose to where
         *        that joint puts it in the world this step. A skinned body is
         *        built once there is one for every joint its mesh names.
         */
        std::vector<core::math::dmat4> joint_matrices;

        /** @brief The velocity of the scene's wind at the body, written by the owner before each step; 0 without one.
         */
        core::math::vec3 scene_wind{};

        // Applied to every particle that is not pinned and cleared at the
        // next step.
        core::math::vec3 velocity_change{};
        bool wake_requested{false};

        // Reported by the world after every step: whether the body is in
        // the simulation, whether it sleeps, and every particle's position
        // after the previous step and after the latest one (index-aligned
        // with the mesh's positions; empty while it is not built), each
        // relative to a world position in doubles, @ref previous_origin and
        // @ref origin, so a body far from the world's origin keeps its
        // shape to the float's precision near it.
        bool simulated{false};
        bool sleeping{false};
        std::vector<core::math::vec3> previous;
        std::vector<core::math::vec3> current;
        core::math::dvec3 previous_origin{};
        core::math::dvec3 origin{};
        /** @brief Advances with every step that wrote @ref current. */
        std::uint64_t steps{0};

        // The owning node's effective-active state, from on_active_changed.
        bool active{true};

        // Set while registered with a world.
        runtime::node* owner{nullptr};
        world* attached{nullptr};

        /** @brief Drops the velocity change and wake request waiting for the next step. */
        void clear_pending();
    };
} // namespace runtime::physics
