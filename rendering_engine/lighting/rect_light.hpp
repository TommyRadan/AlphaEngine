// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <memory>

#include <core/export.hpp>
#include <rendering_engine/lighting/light.hpp>

namespace rendering_engine
{
    /**
     * @brief A rectangle that emits light from its face: an area light,
     *        shaded through linearly transformed cosines
     *        (rendering_engine/lighting/ltc.hpp).
     *
     * The rectangle is centred on its owner's world position, emits along
     * its owner's forward (+X) axis, and lies across its owner's world +Y
     * (its width) and +Z (its height) axes, the owner's scale aside (see
     * @ref place_light). Its colour times its intensity is the radiance of
     * its face, so a larger rectangle gives more light, and its light falls
     * off with distance on its own, as an area does; the range only windows
     * it to nothing, measured from the centre.
     */
    struct ALPHA_API rect_light : light
    {
        rect_light();

        /**
         * @brief A new rectangle light on the constructor's terms, made in the
         *        engine's code. Game code makes one this way: one a game module
         *        library made itself may carry the library's copy of its virtual
         *        table (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<rect_light> create();

        /** @brief The rectangle's width (along its owner's +Y) and height (along its owner's +Z), in world units. */
        float width{1.0f};
        float height{1.0f};

        /** @brief Emits from both faces; otherwise only from the face its owner's forward axis points out of. */
        bool two_sided{false};

        /**
         * @brief Renders a shadow from the light's centre into the shadow
         *        atlas, as a point light does (see @ref local_shadow_pass),
         *        its penumbra widened by the light's size.
         */
        bool cast_shadow{false};

        /**
         * @brief Distance from the centre at which the light is windowed to
         *        nothing, through the same window as point_light::range, so it
         *        lights a bounded part of the view. 0 means no range: it then
         *        reaches every cluster. It should exceed the rectangle's size.
         */
        float range{0.0f};
    };
} // namespace rendering_engine
