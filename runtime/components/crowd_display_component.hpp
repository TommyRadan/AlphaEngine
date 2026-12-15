// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_display_component.hpp
 * @brief Draws the engine's crowd agents: instanced meshes near and mid,
 *        cards far.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/mat4.hpp>
#include <core/math/trs.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/crowd/display_bands.hpp>

namespace assets
{
    struct animation_texture;
} // namespace assets

namespace rendering_engine
{
    struct gltf_model;
    struct instanced_mesh;
    struct material;
    struct mesh_asset;
    struct render_world;
} // namespace rendering_engine

namespace runtime
{
    struct animated_instances_component;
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
     * **Animated near agents.** With @ref near_model and @ref near_animation
     * set (or @ref set_near_sources), the near band draws each agent as a
     * GPU-skinned copy of that model in place of @ref near_mesh, through an
     * @ref animated_instances_component of its own: one instanced draw per
     * skinned primitive, posed in the vertex stage from the animation
     * texture. Each agent plays the gait of @ref near_gaits nearest its speed
     * (runtime/crowd/gaits.hpp), cross-fading over @ref near_fade seconds
     * when it changes gait, at the rate that keeps its feet with the ground,
     * from a time of its own so neighbours do not step together. The copies
     * stand on the agents' feet wherever the node is, its matrix undone, and
     * keep their clip's time while they stay near; one whose agent leaves the
     * band, is promoted or despawned is removed. A copy is turned so the
     * fastest gait that travels goes the way its agent walks, which needs a
     * texture baked in place: with none, the model is drawn as it is
     * authored, and must face +X. Until the texture and the model have
     * loaded, and when either fails to, the model loads but cannot be drawn
     * (no skinned node, say), or the texture has no clip, the near band draws
     * @ref near_mesh.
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

        /**
         * @brief Writes the agents' instances into the draws, and moves the
         *        animated near agents on by the frame's game time; called once
         *        per frame by the render extraction.
         */
        void extract(node& owner);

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

        /** @brief The glTF model the near band animates: a path, or a GUID; empty for @ref near_mesh. */
        std::string near_model;
        /** @brief The animation texture baked from @ref near_model: a path, or a GUID. */
        std::string near_animation;
        /**
         * @brief The near agents' gaits, as @ref crowd::parse_gaits reads
         *        them ("idle, walk, jog=3"): each a clip of the texture and
         *        the speed it walks at, the pace it was baked in place at
         *        where none is given; empty plays the texture's first clip.
         */
        std::string near_gaits;
        /** @brief Seconds a near agent cross-fades over when it changes gait. */
        float near_fade{0.25f};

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

        /**
         * @brief Animates the near band with @p texture's clips over @p model
         *        in place of what @ref near_model and @ref near_animation
         *        name; @p reference names the texture's upload, as
         *        @ref animated_instances_component::set_sources takes it.
         *        Both null go back to the fields; one null draws
         *        @ref near_mesh, as a source that failed to load does.
         */
        void set_near_sources(std::shared_ptr<const assets::animation_texture> texture,
                              std::shared_ptr<const rendering_engine::gltf_model> model,
                              std::string_view reference = {});

        /**
         * @brief The copies the near band animates: present while a near model
         *        and texture are named (@ref near_model and @ref near_animation)
         *        or either is given (@ref set_near_sources), even while
         *        @ref near_mesh draws in their place because they have not
         *        loaded, one is missing or they cannot draw; null otherwise.
         */
        const animated_instances_component* near_instances() const noexcept;

        /**
         * @brief The copy of @ref near_instances drawing @p agent, by index;
         *        none for an agent the last extraction did not animate.
         */
        std::optional<std::size_t> near_instance(crowd::agent_handle agent) const noexcept;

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

        // Makes, keeps or drops the near band's animated copies by the
        // fields and the sources given; true while copies are wanted, whether
        // or not they can draw yet.
        bool sync_animated(node& owner);
        // Reads the gaits against the texture once it has loaded.
        void resolve_gaits();
        // Draws an agent of slot @p slot in the near band, animated, in the space of the node whose inverse
        // matrix is @p owner_inverse and whose turn and scale undone are @p owner_turn; false when no copy draws it.
        bool animate(std::uint32_t slot,
                     const crowd::agent_view& agent,
                     const core::math::dmat4& owner_inverse,
                     const core::math::trs& owner_turn);
        // Removes slot @p slot's copy, the last copy taking its index.
        void remove_copy(std::uint32_t slot);
        void drop_animated();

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
        // generation they belong to: an agent new to the slot starts afresh;
        // and, animated near, its copy, its gait and rate, and the frame it
        // was last drawn on.
        static constexpr std::size_t no_copy = static_cast<std::size_t>(-1);
        struct slot_state
        {
            std::uint32_t generation{0};
            crowd::display_band band{crowd::display_band::near};
            float heading{0.0f};
            std::size_t copy{no_copy};
            std::size_t gait{no_copy};
            float rate{1.0f};
            std::uint64_t seen{0};
        };
        std::vector<slot_state> m_slots;

        // The near band's animated copies, the fields or sources they were
        // made from, and the slot each copy draws, by its index.
        std::unique_ptr<animated_instances_component> m_animated;
        std::string m_animated_model;
        std::string m_animated_animation;
        std::shared_ptr<const assets::animation_texture> m_given_texture;
        std::shared_ptr<const rendering_engine::gltf_model> m_given_model;
        std::string m_given_reference;
        std::vector<std::uint32_t> m_copy_slots;
        // The gaits read against the texture: their clips and speeds,
        // slowest first, and the turn that faces a copy the way it walks.
        std::string m_gaits_text;
        const assets::animation_texture* m_gaits_texture{nullptr};
        std::vector<std::size_t> m_gait_clips;
        std::vector<float> m_gait_speeds;
        float m_turn{0.0f};
        std::uint64_t m_frame{0};
        // Whether the last extraction animated the near band.
        bool m_animating{false};

        rendering_engine::render_world* m_world{nullptr};
        bool m_active{true};
    };
} // namespace runtime
