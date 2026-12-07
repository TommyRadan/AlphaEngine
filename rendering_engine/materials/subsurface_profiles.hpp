// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file subsurface_profiles.hpp
 * @brief The scattering profiles the frame's materials scatter by, numbered for the screen-space diffusion.
 *
 * While the diffusion runs, a material with a scattering profile writes the profile's number into the alpha of the
 * pixels it draws, and @ref subsurface_scattering_pass reads the profile's colour and radius from this table by it.
 * Materials with the same profile share its number, held while any of them holds it. The number travels as a
 * half-precision float, exact up to 2048, so @ref subsurface_profiles::capacity stays well under that.
 */

#pragma once

#include <array>
#include <cstdint>
#include <mutex>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace rendering_engine
{
    class ALPHA_API subsurface_profiles
    {
    public:
        /** @brief The most profiles held at once; profile 0 is none. */
        static constexpr uint32_t capacity = 255;

        /** @brief One entry a profile, @c capacity + 1 of them: the colour in xyz and the radius in w, 0 for none. */
        using table_type = std::array<core::math::vec4, capacity + 1>;

        /**
         * @brief The number of the profile of @p color and @p radius, held once more: an existing profile's if one
         *        has the same values, else a free one, or 0 (none) when the table is full or the profile scatters
         *        nothing (a radius or every channel of the colour at 0).
         */
        uint32_t acquire(const core::math::vec3& color, float radius);

        /** @brief Lets go of one hold on profile @p index; the last frees its number. 0 is ignored. */
        void release(uint32_t index);

        /** @brief A copy of the table and the revision it was taken at. */
        table_type table(uint64_t* revision = nullptr) const;

        /** @brief Bumped whenever an entry of the table changes. */
        uint64_t revision() const;

        /** @brief The profiles held. */
        uint32_t count() const;

    private:
        mutable std::mutex m_mutex;
        table_type m_table{};
        std::array<uint32_t, capacity + 1> m_holds{};
        uint64_t m_revision{0};
        uint32_t m_count{0};
    };

    /** @brief The profiles every standard material numbers its scattering by, one table in the process. */
    ALPHA_API subsurface_profiles& standard_subsurface_profiles();
} // namespace rendering_engine
