// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hair_renderer.hpp
 * @brief Draws the world's strand hair: its render strands, or cards over
 *        its guides far away, into each view's scene and the directional
 *        light's shadow cascades, self-shadowed through a deep opacity map.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/hair/hair.hpp>
#include <rendering_engine/hair/hair_lod.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct directional_shadow_data;
    struct frame_context;
    class hair_simulator;
    struct render_world;

    /** @brief The texels a side of a hair's deep opacity map. */
    inline constexpr std::uint32_t hair_opacity_map_size = 256;

    /**
     * @brief The depths of the deep opacity map's four layers beyond the hair's front, as shares of the map's
     *        depth range: each layer holds the opacity of the hair from the front to its depth.
     */
    inline constexpr std::array<float, 4> hair_opacity_layers{0.02f, 0.06f, 0.15f, 0.4f};

    /** @brief The opacity a fibre covering a texel adds to the deep opacity map. */
    inline constexpr float hair_fibre_opacity = 1.0f;

    /** @brief How much of a light the opacity of one fibre takes, through the opacity map: e^{-falloff opacity}. */
    inline constexpr float hair_light_falloff = 0.5f;

    /**
     * @brief How wide a card is, as a share of the spacing of the guides: narrower than the spacing, since a
     *        card faces the camera where the strands it stands for are often seen along their length.
     */
    inline constexpr float hair_card_width = 0.7f;

    /** @brief One hair draw's parameters, as @c shaders/passes/hair.hlsl reads them (std140). */
    struct gpu_hair_draw
    {
        core::math::mat4 view_projection{};
        core::math::mat4 opacity_view_projection{};
        core::math::vec4 facing{};
        core::math::vec4 color_roughness{};
        core::math::vec4 shading{};
        core::math::vec4 layers{};
        core::math::vec4 light{};
        core::math::vec4 params{};
        core::math::vec4 counts{};
        core::math::vec4 cards{};
    };
    static_assert(sizeof(gpu_hair_draw) == 256, "gpu_hair_draw must match HairDraw in hair.hlsl");

    /** @brief The radius a strand is drawn at where its strands carry none, in their units: a hair's. */
    inline constexpr float hair_default_radius = 0.00004f;

    /** @brief The least spacing a hair's cards are drawn at, in its strands' units. */
    inline constexpr float hair_min_card_spacing = 0.002f;

    /**
     * @brief The spacing a hair's cards are drawn at: the spacing of its guides' roots (@ref hair_guide_spacing),
     *        or, with fewer than two guides, the spread of its render strands' roots, at least
     *        @ref hair_min_card_spacing.
     */
    ALPHA_API float hair_card_spacing(const assets::strand_asset& strands);

    /** @brief The radius @p set's point @p point is drawn at: its own, or @ref hair_default_radius without one. */
    ALPHA_API float hair_point_radius(const assets::strand_set& set, std::size_t point) noexcept;

    /**
     * @brief What @p strands' points carry beside their positions, as @c hair.hlsl reads them: per point its
     *        radius (@ref hair_point_radius; for @p cards, the guides', half of @ref hair_card_width of
     *        @p spacing, @ref hair_card_spacing when 0), its share of its strand's length, 1 for its strand's
     *        last point, and a hash of its strand in [0, 1).
     */
    ALPHA_API std::vector<core::math::vec4>
    pack_hair_point_info(const assets::strand_asset& strands, bool cards, float spacing = 0.0f);

    /**
     * @brief The share of a card @p strands' render strands cover: the width of the strands a guide stands for,
     *        laid side by side, each its mean diameter (@ref hair_point_radius) times @p width_scale, over the
     *        card's width, at most 1; so a hair covers as much drawn as cards as drawn as its strands. @p spacing
     *        is the cards' (@ref hair_card_spacing when 0).
     */
    ALPHA_API float hair_card_coverage(const assets::strand_asset& strands, float width_scale, float spacing = 0.0f);

    /**
     * @brief The view-projection of a deep opacity map over @p bounds (render space) seen from a directional
     *        light shining along @p direction: an orthographic box over the light's rotation, its depth the
     *        box's extent along the light; @p depth_range receives that extent and @p pixels_per_unit the map's
     *        texels per unit across.
     */
    ALPHA_API core::math::mat4 hair_opacity_view_projection(const core::math::aabb& bounds,
                                                            const core::math::vec3& direction,
                                                            float& depth_range,
                                                            float& pixels_per_unit);

    /**
     * @brief Draws strand hair (@c shaders/passes/hair.hlsl).
     *
     * Each frame @ref update gathers the world's drawn hair: a hair the
     * simulator stepped draws its render strands from the simulator's
     * points, and its cards from its guides as they stepped; on a device
     * without the simulation (@ref render_feature::hair_simulation) it draws
     * cards alone, over its guides in their rest shape placed by their roots'
     * frames, which the renderer writes each frame. Each view picks a hair's
     * level by its size on screen (hair_lod.hpp, the level kept from the view
     * before for the hysteresis); the ribbons face the view's camera, are at
     * least a pixel wide, and cover their share of a pixel.
     *
     * In the shadow stage a hair that casts shadows draws its depth into each
     * active cascade of the directional light's shadow map, facing the light.
     * In the scene stage, after the sky and the clouds, the hair writes the
     * scene depth where a ribbon covers at least half of a pixel, then blends
     * over the scene colour by the share of each pixel it covers, tested
     * against that depth, so a strand thinner than a pixel keeps its coverage
     * under temporal AA over the sky as over the scene, and the strands
     * behind one that covers its pixels stay hidden; the thin strands blend
     * in no order among themselves and write no depth, so every pass after
     * them that reads the scene depth or the motion vectors takes their
     * pixels for the background's: the transparent surfaces and particles
     * draw over them, the particles collide and fade against what lies behind
     * them, the temporal upscaler (temporal AA, FSR 2 and its reactive mask)
     * reprojects them by the background's motion, so a moving strand trails,
     * and the depth of field, the motion blur, the volumetric fog and frame
     * generation blur, fog and move them as the background (a target of the
     * hair's own depth and motion for those passes is not drawn). While the
     * view has a shadowing directional light (or else its first directional
     * light), a hair draws its deep opacity map first: its front depth as the
     * light sees it, then the opacity of the hair beyond that front in four
     * layers, over a box that holds the hair; the scene draw then dims that
     * light by the hair in front of each fragment and looks the cascades up
     * where the light enters the hair. Strands stay out of the ray-tracing
     * scene, the local lights' shadow atlas and the virtual shadow map.
     *
     * The scene draws use the view's reversed depth (view_depth.hpp); the
     * cascades and the opacity maps keep the light's: near 0 and far 1,
     * cleared to 1 and tested with less.
     */
    class ALPHA_API hair_renderer
    {
    public:
        /**
         * @brief Builds the hair's pipelines on @p device, drawing the scene with @p scene_frame_layout at slot 0;
         *        @p shadow_resolution is the cascades' size the shadow settings ask for.
         */
        hair_renderer(gpu::device& device, gpu::bind_group_layout scene_frame_layout, std::uint32_t shadow_resolution);
        ~hair_renderer();

        hair_renderer(const hair_renderer&) = delete;
        hair_renderer& operator=(const hair_renderer&) = delete;

        /** @brief Whether its pipelines were built. */
        bool supported() const noexcept
        {
            return m_supported;
        }

        /** @brief Gathers @p world's drawn hair for the frame, with the strands @p simulator stepped. */
        void update(const render_world& world, const hair_simulator* simulator);

        /** @brief The hair the last update gathered. */
        std::size_t drawn() const noexcept;

        /** @brief The level the drawn hair at @p index drew at last. */
        hair_level level(std::size_t index) const noexcept;

        /**
         * @brief Picks each hair's level for the view, but in a reflection probe's capture view, and writes the
         *        casting hair's draws into @p shadow's active cascades, for @ref record_shadow.
         */
        void prepare_shadow(const frame_context& ctx, const directional_shadow_data& shadow);

        /** @brief The opacity maps the last @ref prepare_view has its view draw, for a test to read. */
        std::size_t opacity_draw_count() const noexcept;

        /** @brief The draws the last @ref prepare_shadow wrote, a hair's per cascade, for a test to read. */
        std::size_t shadow_draw_count() const noexcept
        {
            return m_shadow_draws.size();
        }

        /** @brief Draws the casting hair's depth into the cascades @ref prepare_shadow wrote the draws of. */
        void record_shadow(gpu::command_encoder& encoder);

        /** @brief Picks each hair's level for the view and writes its draws; false when there is nothing to draw. */
        bool prepare_view(const frame_context& ctx);

        /** @brief Draws the opacity maps and then the hair into the view's scene colour and depth. */
        void record_view(gpu::command_encoder& encoder);

    private:
        struct instance;
        struct view_draw;

        // One hair's depth drawn into one cascade.
        struct shadow_draw
        {
            std::uint32_t cascade{0};
            gpu::bind_group group{};
            std::uint32_t offset{0};
            std::uint32_t vertices{0};
        };

        void release_instance(instance& state);
        void select_levels(const frame_context& ctx);
        bool make_static(instance& state, const hair_proxy& proxy);
        bool make_opacity_map(instance& state);
        gpu::bind_group data_group(instance& state, hair_level level);

        gpu::device* m_device{nullptr};
        bool m_supported{false};
        gpu::bind_group_layout m_frame_layout{};
        std::uint32_t m_shadow_resolution{1};
        gpu::bind_group_layout m_data_layout{};
        gpu::bind_group_layout m_front_layout{};
        gpu::bind_group_layout m_opacity_layout{};
        std::array<gpu::shader_module, 8> m_shaders{};
        gpu::pipeline m_scene_pipeline{};
        gpu::pipeline m_scene_depth_pipeline{};
        gpu::pipeline m_depth_pipeline{};
        gpu::pipeline m_opacity_pipeline{};
        std::vector<std::unique_ptr<instance>> m_instances;
        std::vector<instance*> m_frame;
        std::vector<const hair_proxy*> m_drawn;
        std::vector<view_draw> m_view;
        gpu::render_target m_view_target{};
        gpu::bind_group m_view_frame_group{};
        std::array<std::uint32_t, 3> m_view_frame_offsets{};
        // The cascades' layer targets over the published map, made again when it changes.
        gpu::texture m_shadow_map{};
        std::vector<gpu::render_target> m_shadow_targets;
        std::vector<shadow_draw> m_shadow_draws;
    };
} // namespace rendering_engine
