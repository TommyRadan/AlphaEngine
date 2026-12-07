// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <memory>

#include <core/export.hpp>
#include <rendering_engine/lighting/light.hpp>

namespace rendering_engine
{
    /**
     * @brief A tube that emits light from all of its surface, such as a
     *        fluorescent or neon tube: an area light, shaded through
     *        linearly transformed cosines (rendering_engine/lighting/ltc.hpp)
     *        as a capsule, a cylinder with a hemisphere at each end.
     *
     * The tube is centred on its owner's world position and runs along its
     * owner's world +Y axis, the owner's scale aside (see @ref place_light).
     * Its colour times its intensity is the radiance of its surface, as a
     * @ref rect_light's is of its face; the range only windows it to
     * nothing, measured from the centre.
     */
    struct ALPHA_API tube_light : light
    {
        tube_light();

        /**
         * @brief A new tube light on the constructor's terms, made in the
         *        engine's code. Game code makes one this way: one a game module
         *        library made itself may carry the library's copy of its virtual
         *        table (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<tube_light> create();

        /** @brief The length of the tube's axis, between its caps' centres, in world units. */
        float length{1.0f};

        /** @brief The tube's radius, in world units. */
        float radius{0.05f};

        /**
         * @brief Renders a shadow from the light's centre into the shadow
         *        atlas, as a point light does (see @ref local_shadow_pass),
         *        its penumbra widened by the light's size.
         */
        bool cast_shadow{false};

        /**
         * @brief Distance from the centre at which the light is windowed to
         *        nothing, as rect_light::range is. 0 means no range. It
         *        should exceed half the length.
         */
        float range{0.0f};
    };
} // namespace rendering_engine
