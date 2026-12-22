// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file foliage_component.hpp
 * @brief Component that makes a node a foliage layer: plants of a few types
 *        scattered over the ground, drawn as instances that sway in the
 *        wind.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <alpha/config.hpp>
#include <assets/foliage.hpp>
#include <assets/foliage_layer.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/foliage/foliage_material.hpp>
#include <rendering_engine/foliage/foliage_renderer.hpp>

namespace rendering_engine
{
    struct material;
    struct mesh_asset;
    struct render_world;
    struct texture_asset;
} // namespace rendering_engine

namespace runtime::physics
{
    struct instance_collider_state;
} // namespace runtime::physics

namespace runtime
{
    struct engine_services;
    struct node;

    /**
     * @brief Makes its node a foliage layer: the plants of the types its
     *        description names (assets/foliage_layer.hpp, a
     *        @c .foliage.json file), in the node's space, each drawn at the
     *        level of detail its distance from the active camera calls for
     *        and swaying in the component's @ref wind
     *        (rendering_engine/foliage/foliage_renderer.hpp).
     *
     * The plants are a @c .foliage file's (@ref set_instances, assets/
     * foliage.hpp), or, without one, scattered by the description's rules
     * (@ref scatter): over the terrain on the same node
     * (runtime/components/terrain_component.hpp), its splat map's layers
     * and holes included, or, with no terrain, over the description's area
     * on level ground; a terrain whose maps are set again scatters them
     * again. Scene files save the description and the plants' file by the
     * reference each was set from, a GUID or a path, and the wind. A layer
     * of a streamed world is cut into a layer per cell of its grid, each
     * naming a file of the plants that stand in its cell
     * (assets/world_partition.hpp), so its plants load with their cells.
     *
     * The render extraction (@ref extract) brings the plants' draws in
     * @c owner.scene()->world() up to the active camera each frame: on the
     * first after the description is set, it makes each type's material
     * (registering the foliage template with the renderer's material
     * library on the first layer) and finds its meshes through the asset
     * cache, and on any frame it buckets plants set since the last into
     * cells. @ref on_destroy, called before the component is freed with
     * its node (or removed), removes the draws.
     *
     * With the engine's physics, the plants of the types with a
     * @c collision collide as upright capsules on the description's
     * collision layer, static bodies of the physics world, one for each
     * cell of the layer's grid (runtime/physics/physics_body.hpp,
     * @c instance_collider_state): a query that hits one reports the node.
     * The extraction places them again where the plants, the description or
     * the node's place changed, and the world builds them at its next step;
     * they report no collision events and stay out of the navigation
     * meshes.
     */
    struct ALPHA_API foliage_component
    {
        foliage_component();
        ~foliage_component();

        foliage_component(foliage_component&&) noexcept;
        foliage_component& operator=(foliage_component&&) noexcept;
        foliage_component(const foliage_component&) = delete;
        foliage_component& operator=(const foliage_component&) = delete;

        /** @brief A layer with this one's description, plants and wind, which makes its own draws and materials. */
        foliage_component clone() const;

        /** @brief Notes the node's scene's render world, which the draws go into. */
        void on_attach(node& owner);

        /** @brief Removes the draws. Called before the component is freed. */
        void on_destroy();

        /**
         * @brief Brings the draws up to the active camera of the node's
         *        scene, after scattering the plants, placing their colliders,
         *        making the materials and finding the meshes when they are
         *        due. Called once per frame by the render extraction; a
         *        layer with no render world, GPU, renderer or asset cache
         *        scatters its plants and places their colliders alone.
         */
        void extract(node& owner);

        /** @brief Hides the draws while the node is inactive. Called by @ref node::set_active. */
        void on_active_changed(node& owner, bool active);

        /**
         * @brief Reads the description @p reference names, a GUID or a VFS
         *        path of a @c .foliage.json file, looked up in @p services'
         *        asset database for a GUID, and keeps @p reference to save
         *        it by; an empty reference clears it, which draws nothing.
         *
         * @return false, leaving the description as it was, when it does
         *         not read (logged).
         */
        bool set_layer(const std::string& reference, const engine_services* services);

        /** @brief Sets the description to @p layer, saved by @p reference (empty: not saved). */
        void set_layer(assets::foliage_layer layer, std::string reference = {});

        /** @brief The description; one with no types until one is set. */
        const assets::foliage_layer& layer() const noexcept
        {
            return m_layer;
        }

        /** @brief The reference the description was set from, or empty. */
        const std::string& layer_reference() const noexcept
        {
            return m_layer_reference;
        }

        /**
         * @brief Reads the plants of the @c .foliage file @p reference
         *        names (assets::decode_foliage), as @ref set_layer reads the
         *        description, and keeps @p reference to save them by; an
         *        empty reference clears them, so the description's rules
         *        scatter the plants again.
         *
         * @return false, leaving the plants as they were, when the file
         *         does not read (logged).
         */
        bool set_instances(const std::string& reference, const engine_services* services);

        /** @brief Sets the plants to @p instances, saved by @p reference (empty: not saved, nor scattered again). */
        void set_instances(std::vector<assets::foliage_instance> instances, std::string reference = {});

        /** @brief The plants, in the node's space. */
        const std::vector<assets::foliage_instance>& instances() const noexcept;

        /** @brief The reference the plants were read from, or empty. */
        const std::string& instances_reference() const noexcept
        {
            return m_instances_reference;
        }

        /**
         * @brief Scatters the description's rules (assets::scatter_foliage)
         *        over the terrain on @p owner, the node the component is
         *        attached to, or, with none, over the description's area at
         *        height 0, and takes the plants it places, which are not
         *        saved; a layer with neither places none.
         *
         * @return how many plants it placed.
         */
        std::size_t scatter(node& owner);

        /**
         * @brief Paints plants of type @p type over the disc of @p radius
         *        metres around @p centre (X, Y of the node's space), which a
         *        tool calls under a brush: the type's plants within the disc
         *        are replaced by those its rule (assets::scatter_foliage;
         *        one plant per square metre of any scale 1 for a type with
         *        none) places there over the ground, the terrain on
         *        @p owner, the node the component is attached to, or, with
         *        none, the colliders straight below in the physics world
         *        (the layer's own left out), or level ground at height 0
         *        without either. The rule's cells depend on where they are
         *        alone, so painting a spot again places the same plants.
         *        The plants are then the component's own, not scattered
         *        again, and differ from their file until @ref save.
         *
         * @return how many plants it placed; 0 for a type the description
         *         lacks or a radius that is not positive.
         */
        std::size_t paint(node& owner, const core::math::vec2& centre, float radius, uint32_t type);

        /**
         * @brief Removes the plants within @p radius metres of @p centre
         *        (X, Y of the node's space), of type @p type alone when it
         *        is set, as a tool's eraser does; as @ref paint, the plants
         *        are then the component's own and differ from their file
         *        until @ref save.
         *
         * @return how many plants it removed.
         */
        std::size_t erase(const core::math::vec2& centre, float radius, std::optional<uint32_t> type = std::nullopt);

        /**
         * @brief Writes the plants to the @c .foliage file they are saved by
         *        (@ref instances_reference, a GUID looked up in
         *        @p services' asset database, or a VFS path), as a tool
         *        saves what it painted.
         *
         * @return false, with @p error (when given) saying why, when the
         *         plants have no file or it cannot be written (logged).
         */
        bool save(const engine_services* services, std::string* error = nullptr);

        /**
         * @brief The wind every type sways in, which every extraction hands
         *        the materials; the scene's (runtime/wind.hpp) blows in its
         *        place while there is one, by its strength.
         */
        rendering_engine::foliage_wind wind{};

        /** @brief The plants' draws in the node's scene's render world. */
        const rendering_engine::foliage_renderer& renderer() const noexcept
        {
            return m_renderer;
        }

        /** @brief What the last extraction drew. */
        const rendering_engine::foliage_draw_stats& stats() const noexcept
        {
            return m_renderer.stats();
        }

#if ALPHA_WITH_PHYSICS
        /** @brief The plants' colliders; null while the node's engine has no physics world. */
        const physics::instance_collider_state* colliders() const noexcept
        {
            return m_colliders.get();
        }
#endif

        /**
         * @brief The material level @p level of type @p type draws with:
         *        the type's, or the level's own for a billboard or a level
         *        with an albedo of its own; null until an extraction makes
         *        it, or for a type or a level the layer lacks.
         */
        rendering_engine::material* material(std::size_t type, std::size_t level = 0) const noexcept;

    private:
        // What a type is drawn with, made by the extraction: its levels'
        // meshes, its material, a level's own for a billboard or a level
        // with an albedo of its own, and the textures they draw.
        struct type_resources
        {
            std::array<std::shared_ptr<const rendering_engine::mesh_asset>, assets::foliage_layer_max_levels> meshes{};
            std::unique_ptr<rendering_engine::material> material;
            std::array<std::unique_ptr<rendering_engine::material>, assets::foliage_layer_max_levels> level_materials{};
            std::vector<std::shared_ptr<rendering_engine::texture_asset>> albedos;
        };

        // Makes the materials and finds the meshes; false when the layer
        // has nothing to draw with.
        bool prepare(const engine_services& services);

#if ALPHA_WITH_PHYSICS
        // Places the colliders of the plants again, where the plants, the
        // description or the node's world matrix changed.
        void update_colliders(node& owner);
#endif

        // Leaves the physics world.
        void release_colliders();

        // The plants, on the heap so the renderer keeps them by reference.
        std::shared_ptr<std::vector<assets::foliage_instance>> m_instances;
        std::string m_instances_reference;
        assets::foliage_layer m_layer{};
        std::string m_layer_reference;

        // Whether the plants are the rules' (none were set), and the
        // terrain maps revision they were scattered over, which scatters
        // them again when it moves.
        bool m_scattered{true};
        bool m_scatter_due{true};
        uint64_t m_scattered_revision{0};

        // The world the draws live in (the owning scene's), and the draws.
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::foliage_renderer m_renderer;
        bool m_active{true};

        // The GPU side, made by the first extraction after the description
        // is set, and the draw settings handed to the renderer.
        std::vector<type_resources> m_types;
        std::vector<rendering_engine::foliage_type_draw> m_draws;
        bool m_resources_due{true};
        bool m_resources_failed{false};
        bool m_instances_due{true};
        std::optional<rendering_engine::foliage_wind> m_applied_wind;

        // Whether the plants' colliders are to be placed again.
        bool m_colliders_due{true};
#if ALPHA_WITH_PHYSICS
        // The plants' colliders in the physics world, on the heap where the
        // world points at them, and the node's world matrix they were
        // placed by.
        std::unique_ptr<physics::instance_collider_state> m_colliders;
        core::math::mat4 m_collider_world{};
#endif
    };
} // namespace runtime
