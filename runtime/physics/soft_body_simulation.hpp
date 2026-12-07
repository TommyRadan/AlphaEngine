// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file soft_body_simulation.hpp
 * @brief The soft bodies of a physics world, as Jolt simulates them: an
 *        implementation detail of physics_world.cpp, which owns one and
 *        calls it around each step.
 *
 * Only the physics world's implementation includes this header; the Jolt
 * physics system it is handed is named by a forward declaration, so no
 * Jolt header reaches here (see physics_world.hpp).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <core/math/vec3.hpp>
#include <runtime/physics/soft_body.hpp>

namespace JPH
{
    // Jolt's own names, declared as the library spells them.
    class PhysicsSystem; // NOLINT(readability-identifier-naming)
    class TempAllocator; // NOLINT(readability-identifier-naming)
} // namespace JPH

namespace runtime::physics
{
    /**
     * @brief Builds, drives and reads back the soft bodies registered with
     *        a world.
     *
     * Records are kept in the order their states were attached, so the
     * bodies are made, and simulated, in the same order on every run.
     */
    class soft_body_simulation
    {
    public:
        /** @brief Maps a collision layer to the object layer of a moving body in the world's scheme. */
        using object_layer_fn = std::uint32_t (*)(std::uint32_t layer);

        soft_body_simulation();
        ~soft_body_simulation();

        soft_body_simulation(const soft_body_simulation&) = delete;
        soft_body_simulation& operator=(const soft_body_simulation&) = delete;
        soft_body_simulation(soft_body_simulation&&) = delete;
        soft_body_simulation& operator=(soft_body_simulation&&) = delete;

        /** @brief Registers @p state for @p owner; its body is built at the next @ref sync_in. */
        void attach(runtime::node& owner, soft_body_state& state);
        /** @brief Unregisters @p state, taking its body out of @p system at once. */
        void detach(JPH::PhysicsSystem& system, soft_body_state& state);
        /** @brief Takes @p state's body out of @p system after its node was disabled. */
        void refresh_active(JPH::PhysicsSystem& system, soft_body_state& state);

        /**
         * @brief Before a step of @p delta_seconds: builds, rebuilds and
         *        removes bodies, applies the settings that change in place,
         *        moves the pinned particles towards their owners, skins the
         *        skinned bodies to their joints, blows the wind and applies
         *        the pending velocity changes; @p temp is the world's scratch
         *        allocator.
         */
        void sync_in(JPH::PhysicsSystem& system,
                     float delta_seconds,
                     object_layer_fn object_layer,
                     JPH::TempAllocator& temp);

        /** @brief After a step: reports every built body's particles and whether it sleeps. */
        void sync_out(JPH::PhysicsSystem& system);

        /** @brief Destroys every body (when @p system is not null) and cuts every state loose. */
        void clear(JPH::PhysicsSystem* system);

        /** @brief The node of the soft body whose Jolt body id is @p id, or null. */
        runtime::node* owner_of(std::uint32_t id) const;

        /** @brief Number of soft bodies in the simulation. */
        std::size_t count() const noexcept;

        /** @brief Appends every soft body's triangle edges, as of the last step, as line-segment pairs. */
        void debug_lines(std::vector<core::math::vec3>& positions, std::vector<core::math::vec3>& colors) const;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };
} // namespace runtime::physics
