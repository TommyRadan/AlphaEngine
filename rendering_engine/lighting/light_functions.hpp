// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file light_functions.hpp
 * @brief Light functions: a material graph of the light-function domain
 *        (assets/material_graph.hpp) that multiplies a light's colour,
 *        drawn each frame into a layer of one texture array the lit
 *        shaders read.
 *
 * A spot, point or directional light names a light function by an
 * instance of the graph's template (@ref light_proxy::light_function).
 * Each frame the renderer gives each enabled light that names one, up to
 * @ref max_light_functions of them in enable order, a layer of the
 * @ref light_function_atlas, an @c rgba16_float 2D array of
 * @ref light_function_size texels square, and draws the function over it
 * before any view records (@ref light_function_atlas::draw): the graph's
 * generated stages (shaders/include/light_function_stages.hlsli) evaluate
 * it at the place of the light's space each texel stands for. A light past
 * the capacity is drawn without its function, with one warning.
 *
 * **The light's space** (shaders/include/light_function_space.hlsli, whose
 * CPU twins these are): a direction is taken in the light's frame, x its
 * forward axis, y its tangent and z @c cross(forward, tangent).
 *
 * - A spot light's layer is the square across its cone, seen from the
 *   light (@ref light_function_spot_uv).
 * - A point light's layer holds every direction in the octahedral layout
 *   around its forward axis (@ref light_function_octahedral).
 * - A directional light's layer is one tile of its plane, of the light's
 *   @c light_function_size metres square (@ref light_proxy), repeated
 *   along its tangent and third axis over the world
 *   (@ref light_function_plane_uv); the graph scrolls it with its time
 *   node.
 *
 * The packing (lighting/packed_lights.hpp) writes each light's layer into
 * its GPU record, and @c light_function in @c shaders/include/lights.hlsli
 * multiplies the layer's colour into the light; a shadow is not shaped by
 * it, since the function shapes the light, not what blocks it.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct light_proxy;

    /** @brief The texels across a layer of the light-function atlas. */
    inline constexpr uint32_t light_function_size = 256;

    /** @brief The most lights a frame draws with their functions. */
    inline constexpr uint32_t max_light_functions = 16;

    /** @brief How a layer maps the light's space, the @c x of the light block. */
    enum class light_function_kind : uint32_t
    {
        spot = 0,
        point = 1,
        directional = 2,
    };

    /** @brief std140 mirror of a light function's light block (shaders/include/light_function.hlsli). */
    struct gpu_light_function_block
    {
        // x the kind, y a spot light's tan(outer angle), z the seconds since
        // the start, w unused.
        float light[4]{};
    };

    /** @brief The octahedral layout of the unit direction @p d, in [0, 1]^2. */
    ALPHA_API core::math::vec2 light_function_octahedral(const core::math::vec3& d);

    /** @brief The unit direction at @p uv of the octahedral layout. */
    ALPHA_API core::math::vec3 light_function_octahedral_direction(const core::math::vec2& uv);

    /**
     * @brief Where the direction @p d (in the light's frame, x forward) from a
     *        spot light whose outer half-angle has the tangent @p tan_outer
     *        falls in its layer: @c [0, 1]^2 across the cone's square.
     */
    ALPHA_API core::math::vec2 light_function_spot_uv(const core::math::vec3& d, float tan_outer);

    /** @brief The direction in the light's frame the place @p uv of a spot light's layer stands for. */
    ALPHA_API core::math::vec3 light_function_spot_direction(const core::math::vec2& uv, float tan_outer);

    /**
     * @brief Where the world point @p world falls in a directional light's
     *        layer: the fractions of its distances along @p tangent and
     *        @p across (unit, square to the light) over @p size metres.
     */
    ALPHA_API core::math::vec2 light_function_plane_uv(const core::math::vec3& world,
                                                       const core::math::vec3& tangent,
                                                       const core::math::vec3& across,
                                                       float size);

    /** @brief The kind of layer @p light takes, or false for a light that cannot have a function. */
    ALPHA_API bool light_function_kind_of(const light_proxy& light, light_function_kind& out);

    /** @brief Which layer each light with a function takes this frame: see the file comment. */
    class ALPHA_API light_function_layers
    {
    public:
        explicit light_function_layers(uint32_t capacity = max_light_functions) : m_capacity(capacity) {}

        /**
         * @brief Gives each of @p lights that names a function and can have
         *        one a layer, in order, up to the capacity.
         */
        void update(std::span<const light_proxy* const> lights);

        /**
         * @brief The layer @p light draws its function into, or -1; a copy of
         *        a light given one (a sun the atmosphere coloured) finds it by
         *        its function and kind.
         */
        int32_t layer_of(const light_proxy* light) const noexcept;

        /** @brief The lights with a layer, the layer at its index. */
        std::span<const light_proxy* const> lights() const noexcept
        {
            return m_lights;
        }

        /** @brief Whether the last @ref update met a light it had no layer for. */
        bool overflowed() const noexcept
        {
            return m_overflowed;
        }

        uint32_t capacity() const noexcept
        {
            return m_capacity;
        }

    private:
        uint32_t m_capacity;
        std::vector<const light_proxy*> m_lights;
        bool m_overflowed{false};
    };

    /** @brief The texture array light functions are drawn into: see the file comment. */
    class ALPHA_API light_function_atlas
    {
    public:
        explicit light_function_atlas(gpu::device& device);
        ~light_function_atlas();
        light_function_atlas(const light_function_atlas&) = delete;
        light_function_atlas& operator=(const light_function_atlas&) = delete;

        /** @brief Gives the lights with a function their layers, making the array with the first. */
        void update(std::span<const light_proxy* const> lights);

        /**
         * @brief Draws each light's function into its layer at @p seconds
         *        since the start, on @p encoder, ahead of the views.
         */
        void draw(gpu::command_encoder& encoder, double seconds);

        /** @brief The array; invalid before any light names a function. */
        gpu::texture texture() const noexcept
        {
            return m_texture;
        }

        const light_function_layers& layers() const noexcept
        {
            return m_layers;
        }

    private:
        void make_array();

        gpu::device* m_device;
        light_function_layers m_layers;
        gpu::texture m_texture{};
        std::vector<gpu::render_target> m_targets;
        // The light blocks' group, over the upload buffer, made against the
        // layout of the first template drawn, which every light function
        // template shares.
        gpu::bind_group_layout m_block_layout{};
        gpu::bind_group m_block_group{};
        bool m_warned{false};
    };
} // namespace rendering_engine
