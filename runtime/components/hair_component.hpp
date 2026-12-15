// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hair_component.hpp
 * @brief Component that grows strand hair or fur at a node and simulates
 *        it on the GPU.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <assets/strands.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/hair/hair.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace rendering_engine
{
    struct render_world;
} // namespace rendering_engine

namespace runtime
{
    struct node;

    /**
     * @brief A hair's strands and what skins their guides' roots, as
     *        @ref load_hair_strands reads them.
     *
     * For each guide, @ref root_skins holds the joints and weights its root
     * is skinned by: the joints of its triangle's three corners, each weight
     * times the corner's barycentric, so the frame of a guide is the sum of
     * the joints' palette matrices by those weights. Empty when the scalp is
     * not skinned.
     */
    struct hair_strands
    {
        assets::strand_asset strands;

        struct root_skin
        {
            std::array<std::uint16_t, 12> joints{};
            std::array<float, 12> weights{};
        };
        std::vector<root_skin> root_skins;
    };

    /**
     * @brief Reads the strands a hair component names, shared while held.
     *
     * With @p groom set, a @c .groom.json file (by path or GUID) grown over
     * its scalp (the groom's @c scalp: the mesh drawn at the node of that name
     * in that model, else its first mesh); otherwise the strands of
     * @p model's node named @p node (its first strands when @p node is
     * empty), given @p guides guides. A model is read through @p database's
     * cooked model in cooked content, else imported. Null, with the reason in
     * @p error, when the file cannot be read or holds no strands.
     */
    ALPHA_API std::shared_ptr<const hair_strands> load_hair_strands(const std::string& model,
                                                                    const std::string& node,
                                                                    const std::string& groom,
                                                                    std::size_t guides,
                                                                    const assets::asset_database* database,
                                                                    std::string* error = nullptr);

    /** @brief A capsule the strands collide with, in the space of the node named @ref node (the hair's own when empty).
     */
    struct hair_collider
    {
        core::math::vec3 a{0.0f, 0.0f, 0.0f};
        core::math::vec3 b{0.0f, 0.0f, 0.0f};
        float radius{0.0f};
        std::string node;
    };

    /**
     * @brief Gives a node strand hair or fur, which the renderer simulates on
     *        the GPU (@c rendering_engine/hair/hair_simulator.hpp).
     *
     * The strands come from a glTF model's line primitives (@ref model, the
     * node of it named @ref strands_node) or a groom (@ref groom), read when
     * the component attaches and again when one of those changes
     * (@ref load_hair_strands). They lie in the space of the node's mesh: each
     * guide's root rides on the node, and where the node's
     * @c mesh_component skins a scalp with joints (an animator's palette), on
     * the skinning of its root's triangle, so the strands follow a turning
     * head.
     *
     * While it plays, each frame's game time adds to what it has not
     * simulated, and every extraction hands the renderer the whole steps of
     * @c time_step it holds, up to @c rendering_engine::max_hair_steps_per_frame,
     * the rest dropped, with the guides' frames and the colliders placed in
     * render space; a paused game holds the hair still. @ref reset puts it back
     * at rest. Up to @c rendering_engine::max_hair_capsules colliders, each in
     * the space of a node it names, found in the hair's scene by name. A node
     * that moves further than @ref teleport_distance in one frame puts its
     * hair back at rest where it lands, as a move of the render origin does.
     */
    struct ALPHA_API hair_component
    {
        /** @brief Reads the strands and creates the hair's proxy in @c owner.scene()->world(). */
        void on_attach(node& owner);
        /** @brief Destroys the hair's proxy. */
        void on_destroy();
        /** @brief Adds the frame's game time to what the hair has to simulate, while it plays. */
        void on_update(node& owner);
        /** @brief Writes the settings, the steps due, the guides' frames and the colliders into the proxy. */
        void extract(node& owner);
        /** @brief Hides and stops the hair while its node is inactive. */
        void on_active_changed(node& owner, bool active);

        /** @brief The model whose line primitives are the strands, by path or GUID. */
        std::string model;
        /** @brief The node of @ref model drawing the strands; empty for the first that does. */
        std::string strands_node;
        /** @brief A groom file, by path or GUID, grown in place of @ref model's strands when set. */
        std::string groom;
        /** @brief The guides simulated for @ref model's strands; a groom names its own. */
        std::uint32_t guides{64};

        /** @brief Metres per second squared, in the world. */
        core::math::vec3 gravity{0.0f, 0.0f, -9.81f};
        /** @brief An acceleration every free point takes, in the world. */
        core::math::vec3 wind{0.0f, 0.0f, 0.0f};
        float damping{0.08f};
        float root_stiffness{0.6f};
        float tip_stiffness{0.05f};
        float time_step{1.0f / 60.0f};

        /** @brief Metres the node may move in one frame before its hair is put back at rest where it lands; 0 never
         * does. */
        float teleport_distance{1.0f};

        /** @brief The fibres' colour in linear light: what one pass through a fibre lets through. */
        core::math::vec3 color{0.30f, 0.18f, 0.10f};
        /** @brief The fibres' longitudinal roughness, from 0.15 to 1. */
        float roughness{0.35f};
        /** @brief What the strands' radii are multiplied by. */
        float width_scale{1.0f};
        /**
         * @brief The error the cards draw the strands with, in the strands' units; 0 takes the spacing the
         *        cards are drawn at, the guides' roots' spacing. A smaller error turns the hair to cards nearer the
         * camera.
         */
        float card_error{0.0f};

        /** @brief The colliders, the first @ref collider_count of them. */
        std::array<hair_collider, rendering_engine::max_hair_capsules> colliders{};
        std::uint32_t collider_count{0};

        /** @brief Whether the hair casts into the directional light's shadow. */
        bool casts_shadows{true};
        /** @brief Whether the hair is simulated and drawn at all. */
        bool enabled{true};

        /** @brief Starts or resumes the simulation. */
        void play() noexcept
        {
            m_playing = true;
        }

        /** @brief Holds the simulation where it is; the hair stays drawn. */
        void pause() noexcept
        {
            m_playing = false;
            m_pending = 0.0;
        }

        /** @brief Puts the hair back at rest before its next step. */
        void reset() noexcept
        {
            ++m_reset_serial;
            m_pending = 0.0;
        }

        /** @brief Whether the simulation runs. */
        bool playing() const noexcept
        {
            return m_playing;
        }

        /** @brief Sets whether the simulation runs, as @ref play and @ref pause do. */
        void set_playing(bool playing) noexcept
        {
            if (playing)
            {
                play();
            }
            else
            {
                pause();
            }
        }

        /** @brief The steps handed to the renderer since the hair was made or last reset. */
        std::uint64_t steps_run() const noexcept
        {
            return m_steps_run;
        }

        /** @brief The strands held, or null before they are read or when they could not be. */
        const std::shared_ptr<const hair_strands>& strands() const noexcept
        {
            return m_strands;
        }

        /**
         * @brief Gives the hair @p strands in place of what it names, read in
         *        code; null goes back to reading what it names.
         */
        void set_strands(std::shared_ptr<const hair_strands> strands);

        /** @brief The hair's proxy in its scene's world; invalid until attached. */
        rendering_engine::hair_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        void load(const node& owner);

        std::shared_ptr<const hair_strands> m_strands;
        bool m_strands_given{false};
        std::string m_loaded_key;
        bool m_playing{true};
        double m_pending{0.0};
        std::uint64_t m_reset_serial{0};
        std::uint64_t m_steps_run{0};
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::hair_proxy_handle m_proxy{};
        // Where the node was in render space at the last extraction, and the
        // render origin's count then, against which a jump is measured.
        core::math::vec3 m_last_position{0.0f, 0.0f, 0.0f};
        std::uint64_t m_origin_serial{0};
        bool m_placed{false};
    };
} // namespace runtime
