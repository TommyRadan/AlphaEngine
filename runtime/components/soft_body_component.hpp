// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file soft_body_component.hpp
 * @brief Component that makes its node's mesh a soft body: cloth, a flag,
 *        a squashy ball.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/component.hpp>
#include <runtime/physics/soft_body.hpp>

namespace assets
{
    struct mesh_data;
} // namespace assets

namespace runtime
{
    struct node;

    /**
     * @brief Simulates the mesh its node's @ref mesh_component draws as a
     *        soft body (runtime/physics/soft_body.hpp) and draws it where
     *        its particles are.
     *
     * The mesh is the component's procedural shape (a plane for a cloth or
     * a flag, a sphere for a ball: what a scene file's mesh key names, read
     * again from the key with @c assets::mesh_generators), its vertices
     * welded into particles along its seams. The side @ref pin names is
     * pinned: those particles follow the node (a flag's edge on its pole),
     * the rest hang from them, blow in the @ref wind and the scene's
     * (runtime/wind.hpp, by the settings' @c wind_share) and collide with the
     * world's bodies. A mesh with nothing pinned falls and rolls on its own,
     * the node left where it was; a closed one with a @c pressure keeps its
     * volume like a ball.
     *
     * Every rendered frame, after the behaviours' updates, the component
     * gives the mesh component the particles' positions, blended between
     * the last two fixed steps as the rigid bodies are, in the node's space,
     * with normals and tangents worked out from them
     * (@ref mesh_component::set_deformed_mesh); with @c double_sided set
     * the back of each triangle is drawn too, facing the other way, so a
     * cloth shows both its sides with any material. A sleeping body is not
     * uploaded again. The mesh of a node without a procedural shape is not
     * simulated, with a warning.
     *
     * **Skinned cloth.** With a @ref skin_joint, the body follows that joint
     * (a character's chest, for a cape on its back) instead of its node,
     * the joint of the nearest animator on its node or above it, or on a
     * child of one of those (a model spawned from a glTF file keeps its
     * animator on its root joint's node). Once both are there it binds the
     * mesh, where it lies, to the joint, and from then on each fixed step
     * skinning carries it with the joint, the pinned side held on it and
     * the rest free to swing up to @ref skin_max_distance from where the
     * joint carries it at the side furthest from the pinned one (in
     * proportion between), kept off what it covers by the back stop of its
     * settings (@c back_stop_distance). The node, typically a child of the
     * character, is drawn from as before; a body whose joint is not found is
     * not skinned, with a warning, and simulates pinned to its node.
     *
     * A mesh made in code (@ref set_mesh_data) takes the place of the mesh
     * component's procedural shape, and is drawn the same way.
     *
     * Its settings take effect at the next fixed step, the mass, the
     * compliances, the bend and the layer by building the body again at
     * rest. Moving the node more than 2 metres in one step builds it again
     * at rest where the node went.
     *
     * **Cost.** One body: per step, its solver iterations over its edge,
     * shear, bend and attachment constraints and its collisions, on the
     * physics world's worker jobs; per drawn frame, an upload of its mesh.
     * A 32 x 20 flag (693 particles, 1280 triangles) in a gusting wind takes
     * about 0.6 ms a step at 5 iterations in a Release build on a 4-core
     * cloud machine, and a 16 x 20 cape (357 particles) skinned to a
     * walking figure's chest about 0.5 ms (the unit tests' flag and cape
     * cases report them).
     *
     * Move-only; a clone is made from its registered fields.
     */
    struct ALPHA_API soft_body_component
    {
        /** @brief After the behaviours, so it draws where they left the node this frame. */
        static constexpr int update_order = component_order::behaviors + 100;

        soft_body_component();
        explicit soft_body_component(const physics::soft_body_settings& settings,
                                     physics::soft_body_pin pin = physics::soft_body_pin::none);
        ~soft_body_component();

        soft_body_component(const soft_body_component&) = delete;
        soft_body_component& operator=(const soft_body_component&) = delete;
        soft_body_component(soft_body_component&& other) noexcept;
        soft_body_component& operator=(soft_body_component&& other) noexcept;

        /** @brief Registers the soft body with the engine's physics world. */
        void on_attach(node& owner);
        /** @brief Unregisters it, and has the mesh component draw its geometry at rest again. */
        void on_destroy();
        /** @brief Takes the body out of the simulation while the node is disabled. */
        void on_active_changed(node& owner, bool active);
        /** @brief Before each fixed step: hands a skinned body its joint's matrix. */
        void on_fixed_update(node& owner);
        /** @brief Draws the particles where they are this frame. */
        void on_update(node& owner);

        /**
         * @brief Simulates @p data (records leading with a position, a UV and
         *        a normal, with indices) in place of the mesh component's
         *        procedural shape, and draws it on the mesh component the same
         *        way. False, changing nothing, for data of another layout.
         */
        bool set_mesh_data(const assets::mesh_data& data);

        /** @brief The joint the body follows (see the type's description); empty for none. */
        std::string skin_joint() const;
        void set_skin_joint(std::string joint);

        /** @brief Skinned: how far, in metres, the side furthest from the pinned one may swing from the joint's carry.
         */
        float skin_max_distance() const;
        void set_skin_max_distance(float distance);

        /** @brief Whether the body is bound to its joint and follows it. */
        bool is_skinned() const;

        /** @brief How it moves (see @ref physics::soft_body_settings). */
        physics::soft_body_settings settings() const;
        void set_settings(const physics::soft_body_settings& settings);

        /** @brief The side of the mesh pinned to the node. */
        physics::soft_body_pin pin() const;
        void set_pin(physics::soft_body_pin pin);

        /** @brief The body's own wind in metres per second, in world space, besides the scene's. */
        core::math::vec3 wind() const;
        void set_wind(const core::math::vec3& wind);

        /** @brief Adds @p velocity (metres per second, world space) to every particle that is not pinned at the next
         * step. */
        void add_velocity(const core::math::vec3& velocity);
        /** @brief Wakes the body at the next step. */
        void wake();
        /** @brief Builds the body again, at rest at the node, at the next step. */
        void rebuild();

        /** @brief Whether the body is in the simulation. */
        bool is_simulated() const;
        /** @brief Whether the body sleeps. */
        bool is_sleeping() const;
        /** @brief Its particles (0 before it was first made from the mesh). */
        std::size_t particle_count() const;
        /** @brief Particle @p index's position in world space after the latest step; the origin out of range. */
        core::math::dvec3 particle_position(std::size_t index) const;
        /** @brief The simulation mesh the mesh component's shape was welded into, or null before it was made. */
        std::shared_ptr<const physics::soft_body_mesh> mesh() const;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;

        impl& state();
        const impl* state_or_null() const;
        void release();
    };
} // namespace runtime
