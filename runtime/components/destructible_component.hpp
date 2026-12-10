// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file destructible_component.hpp
 * @brief A node that breaks into the pieces of a pre-fractured mesh when
 *        hit hard enough.
 *
 * The node draws and collides as it is (its @ref mesh_component, its
 * collider, its rigidbody) until it breaks: then it is disabled, and in its
 * place the engine's debris pool (runtime/debris_pool.hpp) puts the pieces
 * of its fracture asset (assets/fracture.hpp), each a dynamic body with a
 * convex-hull collider drawn with the node's material, posed where that
 * piece of the node was and thrown by the blow that broke it. The pieces
 * settle, and each goes after the lifetime the component names, or sooner
 * when the pool's budget of pieces is spent.
 *
 * It breaks when a contact the physics world reports on its node meets it
 * with at least @ref destructible_settings::break_impulse
 * (@c physics::collision_event::impulse), or when game code breaks it
 * (@ref destructible_component::break_apart, Lua's
 * @c node:destructible():break_at). Built with the engine's physics only
 * (@c ALPHA_WITH_PHYSICS).
 */

#pragma once

#include <memory>
#include <string>

#include <assets/fracture.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace runtime
{
    struct engine_services;
    struct node;

    /** @brief A fractured mesh loaded from a @c .fracture.json asset (or made in code), shared while held. */
    struct fracture_asset
    {
        /** @brief The path it was loaded from, as a scene file names it; empty for one made in code. */
        std::string path;
        assets::fractured_mesh mesh;
    };

    /**
     * @brief The fracture at @p path: the cooked pieces the asset database in
     *        @p services names for it in cooked content, else the
     *        @c .fracture.json file read through the VFS and fractured
     *        (assets/fracture.hpp). Null, with the reason logged, when there
     *        is none or it is not one. A fracture loaded and still held is
     *        shared.
     */
    ALPHA_API std::shared_ptr<const fracture_asset> load_fracture(const std::string& path,
                                                                  const engine_services* services);

    /** @brief A fracture made in code, with no file behind it. */
    inline std::shared_ptr<const fracture_asset> make_fracture(assets::fractured_mesh mesh)
    {
        auto asset = std::make_shared<fracture_asset>();
        asset->mesh = std::move(mesh);
        return asset;
    }

    /** @brief How a @ref destructible_component breaks and what its pieces do. */
    struct destructible_settings
    {
        /** @brief The contact impulse that breaks it, in newton-seconds; 0 breaks only when asked. */
        float break_impulse{25.0f};
        /** @brief The pieces' density, kilograms per cubic metre of their volume at the node's scale. */
        float density{600.0f};
        /** @brief Seconds of game time each piece lasts before the pool takes it back. */
        float debris_lifetime{10.0f};
        /** @brief Metres per second each piece flies out from the point of the blow, besides the blow's push. */
        float burst_speed{1.0f};
    };

    /** @brief Breaks its node into the pieces of a fracture (see the file comment). */
    struct ALPHA_API destructible_component
    {
        destructible_component() = default;
        explicit destructible_component(std::shared_ptr<const fracture_asset> fracture,
                                        const destructible_settings& settings = {});

        /** @brief The fracture it breaks into; null breaks into nothing. */
        const std::shared_ptr<const fracture_asset>& fracture() const noexcept
        {
            return m_fracture;
        }
        void set_fracture(std::shared_ptr<const fracture_asset> fracture);

        const destructible_settings& settings() const noexcept
        {
            return m_settings;
        }
        void set_settings(const destructible_settings& settings);

        float break_impulse() const noexcept
        {
            return m_settings.break_impulse;
        }
        void set_break_impulse(float impulse);
        float density() const noexcept
        {
            return m_settings.density;
        }
        void set_density(float density);
        float debris_lifetime() const noexcept
        {
            return m_settings.debris_lifetime;
        }
        void set_debris_lifetime(float seconds);
        float burst_speed() const noexcept
        {
            return m_settings.burst_speed;
        }
        void set_burst_speed(float speed);

        /** @brief True once it broke (or a break was asked for), until @ref restore. */
        bool is_broken() const noexcept
        {
            return m_broken;
        }

        /**
         * @brief Breaks @p owner, this component's node, as a blow of
         *        @p impulse (newton-seconds, world space) at world point
         *        @p point would: the engine's debris pool puts the pieces in
         *        at its next update. False, and nothing happens, when it is
         *        broken already, has no fracture or its node no engine.
         */
        bool break_apart(node& owner, const core::math::dvec3& point, const core::math::vec3& impulse);

        /**
         * @brief Makes @p owner whole again: lets it break anew and enables
         *        it with its scene's deferred commands (at once for a node
         *        of no scene). The pieces of its last break stay until their
         *        time is up.
         */
        void restore(node& owner);

        /** @brief Marks it broken; called by the debris pool. */
        void mark_broken() noexcept
        {
            m_broken = true;
        }

    private:
        std::shared_ptr<const fracture_asset> m_fracture;
        destructible_settings m_settings;
        bool m_broken{false};
    };
} // namespace runtime
