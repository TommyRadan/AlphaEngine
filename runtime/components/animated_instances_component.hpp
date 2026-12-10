// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animated_instances_component.hpp
 * @brief Component that draws a crowd of one skinned model as GPU-animated
 *        instances (rendering_engine/animated_instances.hpp), each playing
 *        its own clip of an animation texture (assets/animation_texture.hpp),
 *        and hands the nearest of them to full animators and back.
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
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/trs.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <runtime/node_handle.hpp>

namespace assets
{
    struct animation_texture;
} // namespace assets

namespace rendering_engine
{
    struct gltf_model;
    struct material;
    struct mesh_asset;
    struct render_world;
    struct texture_asset;
} // namespace rendering_engine

namespace runtime
{
    struct node;
    struct engine_services;

    /**
     * @brief Draws many copies of one skinned model, each placed under its
     *        node and playing its own clip, as one GPU-animated instanced draw
     *        per skinned primitive, and hands the nearest copies to full
     *        characters with an @ref animator_component, and back.
     *
     * **Sources.** @ref model names the glTF model drawn (a path or a GUID)
     * and @ref animation the animation texture baked from it (a
     * @c .animtex.json, its path or GUID; assets/animation_texture.hpp), and
     * @ref mesh the node of the model whose skinned primitives are drawn (the
     * first skinned node when empty, as the bake picks it). The component
     * loads them, through the engine's asset cache and database, the first
     * frame it can; code that has them already hands them over with
     * @ref set_sources. Each skinned primitive of the node is drawn with an
     * @c animated_instance material (materials/animated_instance_material.hpp)
     * of its glTF material's base colour and map, metalness and roughness.
     *
     * **Instances.** Each instance is a placement in the node's space (the
     * model's root, which stands the model's +Y-up file upright as
     * @ref instantiate_gltf does, goes under it), a tint and a clip of the
     * texture, played at a speed, looping or held at its end. Its clip's time
     * is the component's animation time times its speed plus its phase, so
     * the component advances one clock (@ref advance, by the game's time,
     * frozen while it is paused) and nothing per instance; the material
     * carries the clock to the GPU, which finds each instance's frame
     * itself (@ref rendering_engine::instance_clip_row), and an instance is
     * written again only when it changes. @ref play_instance switches a clip,
     * cross-fading over a time as the GPU blends the two clips' poses.
     *
     * **Hand-off.** Up to @ref near_count instances nearest the viewer (the
     * active camera, or the point @ref set_viewer gives), within
     * @ref near_distance, are drawn by full characters instead: the model
     * instantiated under a node of its own, kept hidden in a pool of that
     * many, placed where the instance stands, its animator playing the same
     * clip at the same time and speed, so the pose does not pop. An instance
     * whose character falls behind @ref release_distance is handed back the
     * clip and time its animator plays then (by name; one the texture lacks
     * keeps the instance's own). While an instance is handed, its record is
     * left out of the draw and @ref character returns the node to drive
     * (IK, ragdolls, a look at the player: whatever a full animator does).
     *
     * Every frame the render extraction (@ref extract) brings the draws up to
     * the instances. Not saved: the instances, which code and scripts place
     * at run time.
     */
    struct ALPHA_API animated_instances_component
    {
        /** @brief Index of no clip, as @ref find_clip answers an unknown name. */
        static constexpr std::size_t no_clip = static_cast<std::size_t>(-1);

        /** @brief The glTF model drawn: a path, or a GUID of the asset database. */
        std::string model;

        /** @brief The animation texture baked from @ref model: a path, or a GUID. */
        std::string animation;

        /** @brief The model's node whose skinned primitives are drawn; the first skinned node when empty. */
        std::string mesh;

        /** @brief How many of the nearest instances full characters draw; 0 hands none over. */
        uint32_t near_count{0};

        /** @brief How near the viewer, in metres, an instance is handed to a character. */
        float near_distance{10.0f};

        /** @brief How far from the viewer, in metres, a character hands its instance back. */
        float release_distance{12.5f};

        /** @brief Whether the instances cast shadows. */
        bool casts_shadow{true};

        animated_instances_component();
        ~animated_instances_component();
        animated_instances_component(animated_instances_component&& other) noexcept;
        animated_instances_component& operator=(animated_instances_component&& other) noexcept;
        animated_instances_component(const animated_instances_component&) = delete;
        animated_instances_component& operator=(const animated_instances_component&) = delete;

        /** @brief A copy of the settings, sources and instances, drawing and handing nothing yet. */
        animated_instances_component clone() const;

        /**
         * @brief Draws @p texture's clips over @p model in place of what
         *        @ref model and @ref animation name. Either may be null: the
         *        instances then keep time with nothing drawn or handed.
         */
        void set_sources(std::shared_ptr<const assets::animation_texture> texture,
                         std::shared_ptr<const rendering_engine::gltf_model> model);

        /** @brief The animation texture the instances play, or null before it loaded. */
        const assets::animation_texture* texture() const noexcept;

        /** @brief The index of the texture's clip named @p name, or @ref no_clip. */
        std::size_t find_clip(std::string_view name) const noexcept;

        /**
         * @brief Adds an instance at @p placement playing clip @p clip from
         *        @p time seconds into it at @p speed, looping or held at its
         *        end; returns its index.
         */
        std::size_t add_instance(const core::math::trs& placement,
                                 std::size_t clip = 0,
                                 float speed = 1.0f,
                                 float time = 0.0f,
                                 bool loop = true);

        /** @brief Removes every instance, handing every character back to the pool. */
        void clear_instances();

        /** @brief The instances. */
        std::size_t instance_count() const noexcept;

        /** @brief Places instance @p index; false for an index out of range. */
        bool set_instance_placement(std::size_t index, const core::math::trs& placement);

        /** @brief Instance @p index's placement, in the node's space. */
        core::math::trs instance_placement(std::size_t index) const;

        /** @brief Tints instance @p index (linear RGB and opacity, which multiply its colour). */
        bool set_instance_tint(std::size_t index, const core::math::vec4& tint);

        /**
         * @brief Switches instance @p index to clip @p clip, from @p time
         *        seconds into it, cross-fading from what it played over
         *        @p fade_seconds (0 snaps), looping or held at its end; a
         *        handed instance's animator plays it too. False for an index
         *        or a clip out of range.
         */
        bool play_instance(
            std::size_t index, std::size_t clip, float fade_seconds = 0.0f, float time = 0.0f, bool loop = true);

        /** @brief Sets instance @p index's speed, its clip's time carrying on from where it is. */
        bool set_instance_speed(std::size_t index, float speed);

        /** @brief Instance @p index's clip (its animator's, while handed). */
        std::size_t instance_clip(std::size_t index) const;

        /** @brief Instance @p index's clip time, in seconds (its animator's, while handed). */
        float instance_time(std::size_t index) const;

        /** @brief Instance @p index's speed. */
        float instance_speed(std::size_t index) const;

        /** @brief Whether a full character draws instance @p index. */
        bool is_handed(std::size_t index) const;

        /** @brief The node of the character drawing instance @p index, or null when the GPU draws it. */
        node* character(std::size_t index) const;

        /** @brief The animation time, in seconds, the instances' clips play by. */
        double animation_time() const noexcept;

        /**
         * @brief Advances the animation time by @p seconds and the
         *        instances' cross-fades with it. @ref on_update calls it with
         *        the frame's game time.
         */
        void advance(double seconds);

        /** @brief Measures nearness from @p position, in the world, in place of the active camera; none to follow it
         * again. */
        void set_viewer(std::optional<core::math::vec3> position);

        /**
         * @brief Hands the instances nearest @p viewer, a world position, to
         *        characters and takes back those beyond the release
         *        distance. @ref on_update calls it with the viewer; a scene
         *        with no characters yet spawns them first, at its next
         *        deferred commands.
         */
        void update_hand_offs(node& owner, const core::math::vec3& viewer);

        /** @brief The world-space box around every instance the GPU draws, as the last extraction placed them. */
        std::optional<core::math::aabb> world_bounds() const noexcept;

        void on_attach(node& owner);
        void on_update(node& owner);
        void on_destroy();
        void on_active_changed(node& owner, bool active);

        /** @brief Loads the sources once it can and brings the draws up to the instances; the render extraction calls
         * it. */
        void extract(node& owner);

    private:
        struct instance;
        struct draw;
        struct character_slot;
        struct state;

        // Starts the loads @ref model and @ref animation name, once.
        void load_sources(const engine_services* services);
        // Makes the draws once there is a texture, a model and a world.
        void make_draws(const engine_services* services);
        void destroy_draws();
        // Spawns the character pool, at the scene's next deferred commands.
        void request_characters(node& owner);
        void spawn_characters(node& owner);
        void hand_to_character(std::size_t index, std::size_t slot);
        void take_back(std::size_t index);
        // The clip time of instance @p data at the animation time.
        float clip_time(const instance& data) const;
        void mark_changed() noexcept;

        std::unique_ptr<state> m_state;
    };
} // namespace runtime
