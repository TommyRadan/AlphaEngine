// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file half.hpp
 * @brief Conversion between @c float and the IEEE 754 binary16 bit
 *        pattern that 16-bit float textures (@c rgba16_float,
 *        @c rg16_float) store per channel.
 */

#pragma once

#include <cstdint>

namespace core::math
{
    /**
     * @brief The binary16 bit pattern nearest to @p value.
     *
     * Rounds to nearest, ties to even. A finite value whose magnitude
     * rounds above the largest half (65504) becomes an infinity of the
     * same sign, a magnitude below the smallest subnormal half rounds to
     * a signed zero or that subnormal, and a NaN stays a quiet NaN.
     */
    uint16_t float_to_half(float value);

    /** @brief The @c float a binary16 bit pattern @p bits represents (every half is exact as a @c float). */
    float half_to_float(uint16_t bits);
} // namespace core::math
