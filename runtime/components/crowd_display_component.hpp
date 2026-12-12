// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_display_component.hpp
 * @brief Draws the engine's crowd agents: instanced meshes near and mid,
 *        cards far.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/crowd/display_bands.hpp>

namespace rendering_engine
{
    struct instanced_mesh;
    struct material;
    struct mesh_asset;
    struct render_world;
} // namespace rendering_engine

namespace runtime
{
    struct engine_services;
    struct node;

    /**
     * @brief Draws the agents of the engine's crowds (runtime/crowd/crowd_world.hpp),
     *        of one archetype or of all, by their distance from the active camera
     *        (runtime/crowd/display_bands.hpp):
     *        - near: @ref near_mesh with @ref near_material;
     *        - mid: @ref mid_mesh with @ref mid_material (the near mesh and
     *          material where they are not set);
     *        - impostor: a card @ref impostor_width by @ref impostor_height
     *          standing on the agent's feet and turned to face the camera,
     *          drawn with @ref impostor_material (none: nothing is drawn
     *          there);
     *        - hidden beyond the bands' last distance.
     *
     * Each band is one instanced draw on the instanced standard material,
     * so a crowd of thousands costs three draws on every backend. A mesh
     * faces the way its agent walks (+X forward), keeping the way it last
     * walked while it stands. The render extraction (@ref extract) writes
     * the instances every frame. A promoted agent is not drawn: its node
     * draws itself. In tools builds, while the crowd's debug drawing is on,
     * it draws its bands as circles around the camera.
     *
     * Move-only; registered as @c "crowd_display".
     */
    struct ALPHA_API crowd_display_component
    {
        crowd_display_component();
        ~crowd_display_component();
        crowd_display_component(crowd_display_component&&) noexcept;
        crowd_display_component& operator=(crowd_display_component&&) noexcept;
        crowd_display_component(const crowd_display_component&) = delete;
        crowd_display_component& operator=(const crowd_display_component&) = delete;

        /** @brief A component with this one's settings, meshes and materials, drawing nothing yet. */
        crowd_display_component clone() const;

        /** @brief Notes the node's scene's render world, which the agents are drawn in. */
        void on_attach(node& owner);
        /** @brief Removes the draws' proxies. */
        void on_destroy();
        /** @brief Hides the agents while the node is inactive. */
        void on_active_changed(node& owner, bool active);

        /** @brief Writes the agents' instances into the draws; called once per frame by the render extraction. */
        void extract(const node& owner);

        /** @brief The archetype whose agents it draws, by name; empty for every archetype. */
        std::string archetype;
        /** @brief Where each band begins. */
        crowd::display_bands bands{};
        /** @brief Where a mesh's origin sits relative to its agent's feet, turned with the agent: (0, 0, 0.9) stands a
         * mesh 1.8 m tall centred on its origin on the ground. */
        core::math::vec3 mesh_offset{};
        /** @brief The width and height of an impostor's card, in metres. */
        float impostor_width{0.8f};
        float impostor_height{1.8f};
        /** @brief The most agents drawn in a band; the rest of it is left out. */
        std::uint32_t max_instances{20000};

        const std::shared_ptr<rendering_engine::mesh_asset>& near_mesh() const noexcept;
        void set_near_mesh(std::shared_ptr<rendering_engine::mesh_asset> mesh);
        const std::shared_ptr<rendering_engine::material>& near_material() const noexcept;
        void set_near_material(std::shared_ptr<rendering_engine::material> material);
        const std::shared_ptr<rendering_engine::mesh_asset>& mid_mesh() const noexcept;
        void set_mid_mesh(std::shared_ptr<rendering_engine::mesh_asset> mesh);
        const std::shared_ptr<rendering_engine::material>& mid_material() const noexcept;
        void set_mid_material(std::shared_ptr<rendering_engine::material> material);
        const std::shared_ptr<rendering_engine::material>& impostor_material() const noexcept;
        void set_impostor_material(std::shared_ptr<rendering_engine::material> material);

        /** @brief How many agents the last extraction drew in @p band. */
        std::uint32_t drawn(crowd::display_band band) const noexcept;

        /**
         * @brief The heading, in radians about +Z from +X, an extraction
         *        last drew @p agent with; none for an agent it has not drawn,
         *        or whose slot it has since drawn another agent in.
         */
        std::optional<float> heading(crowd::agent_handle agent) const noexcept;

    private:
        // One band's draw: what it draws with, its instances and its proxy.
        struct band_draw
        {
            std::shared_ptr<rendering_engine::mesh_asset> mesh;
            // The material the band was asked to draw with (null for the default), and the one it draws with.
            std::shared_ptr<rendering_engine::material> requested;
            std::shared_ptr<rendering_engine::material> material;
            std::unique_ptr<rendering_engine::instanced_mesh> source;
            rendering_engine::mesh_proxy_handle proxy{};
            std::uint64_t described_revision{0};
            std::vector<core::math::mat4> transforms;
            bool material_failed{false};
        };

        void update_draw(band_draw& draw,
                         const std::shared_ptr<rendering_engine::mesh_asset>& mesh,
                         const std::shared_ptr<rendering_engine::material>& material,
                         bool default_material,
                         const engine_services* services);
        void destroy_proxies();
        static void destroy_proxy(rendering_engine::render_world* world, band_draw& draw);

        std::shared_ptr<rendering_engine::mesh_asset> m_near_mesh;
        std::shared_ptr<rendering_engine::material> m_near_material;
        std::shared_ptr<rendering_engine::mesh_asset> m_mid_mesh;
        std::shared_ptr<rendering_engine::material> m_mid_material;
        std::shared_ptr<rendering_engine::material> m_impostor_material;
        // The card an impostor draws, made from the asset cache the first time.
        std::shared_ptr<rendering_engine::mesh_asset> m_card;

        band_draw m_near;
        band_draw m_mid;
        band_draw m_impostor;
        // An agent's band and heading last frame, kept by its slot with the
        // generation they belong to: an agent new to the slot starts afresh.
        struct slot_state
        {
            std::uint32_t generation{0};
            crowd::display_band band{crowd::display_band::near};
            float heading{0.0f};
        };
        std::vector<slot_state> m_slots;

        rendering_engine::render_world* m_world{nullptr};
        bool m_active{true};
    };
} // namespace runtime
