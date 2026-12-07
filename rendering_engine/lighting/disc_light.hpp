// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <memory>

#include <core/export.hpp>
#include <rendering_engine/lighting/light.hpp>

namespace rendering_engine
{
    /**
     * @brief A disc that emits light from its face: an area light, shaded
     *        through linearly transformed cosines
     *        (rendering_engine/lighting/ltc.hpp), such as a lamp's shade or
     *        a spotlight's lens.
     *
     * The disc is centred on its owner's world position, emits along its
     * owner's forward (+X) axis and lies across its owner's world +Y and +Z
     * axes, the owner's scale aside (see @ref place_light). Its colour times
     * its intensity is the radiance of its face, as a @ref rect_light's is;
     * the range only windows it to nothing, measured from the centre. It
     *
     */
    struct ALPHA_API disc_light : light
    {
        disc_light();

        /**
         * @brief A new disc light on the constructor's terms, made in the
         *        engine's code. Game code makes one this way: one a game module
         *        library made itself may carry the library's copy of its virtual
         *        table (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<disc_light> create();

        /** @brief The disc's radius, in world units. */
        float radius{0.5f};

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
         *        nothing, as rect_light::range is. 0 means no range. It
         *        should exceed the radius.
         */
        float range{0.0f};
    };
} // namespace rendering_engine
