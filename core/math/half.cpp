// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/math/half.hpp>

#include <bit>

namespace core::math
{
    uint16_t float_to_half(float value)
    {
        const uint32_t bits = std::bit_cast<uint32_t>(value);
        const auto sign = static_cast<uint16_t>((bits >> 16) & 0x8000u);
        const uint32_t magnitude = bits & 0x7FFFFFFFu;

        if (magnitude >= 0x7F800000u)
        {
            // Infinity keeps a zero mantissa; a NaN keeps its top payload
            // bits and is forced quiet, so it never collapses to infinity.
            const uint32_t nan_bits = magnitude > 0x7F800000u ? (0x0200u | ((magnitude >> 13) & 0x03FFu)) : 0u;
            return static_cast<uint16_t>(sign | 0x7C00u | nan_bits);
        }
        if (magnitude >= 0x47800000u)
        {
            // 65536 and above: past every value that rounds to 65504.
            return static_cast<uint16_t>(sign | 0x7C00u);
        }
        if (magnitude < 0x38800000u)
        {
            // Below the smallest normal half (2^-14): a subnormal half
            // counts units of 2^-24. Anything up to and including 2^-25
            // rounds (ties to even) to zero.
            if (magnitude <= 0x33000000u)
            {
                return sign;
            }
            const uint32_t exponent = magnitude >> 23;
            const uint32_t mantissa = (magnitude & 0x007FFFFFu) | 0x00800000u;
            const uint32_t shift = 126u - exponent;
            uint32_t result = mantissa >> shift;
            const uint32_t remainder = mantissa & ((1u << shift) - 1u);
            const uint32_t halfway = 1u << (shift - 1u);
            if (remainder > halfway || (remainder == halfway && (result & 1u) != 0u))
            {
                ++result;
            }
            return static_cast<uint16_t>(sign | result);
        }

        // Normal: rebias the exponent from 127 to 15 and drop 13 mantissa
        // bits. A carry out of the mantissa rounds into the next exponent,
        // which for the largest values yields the infinity pattern.
        uint32_t result = (magnitude - 0x38000000u) >> 13;
        const uint32_t remainder = magnitude & 0x1FFFu;
        if (remainder > 0x1000u || (remainder == 0x1000u && (result & 1u) != 0u))
        {
            ++result;
        }
        return static_cast<uint16_t>(sign | result);
    }

    float half_to_float(uint16_t bits)
    {
        const uint32_t sign = static_cast<uint32_t>(bits & 0x8000u) << 16;
        const uint32_t exponent = (bits >> 10) & 0x1Fu;
        uint32_t mantissa = bits & 0x03FFu;

        if (exponent == 0x1Fu)
        {
            return std::bit_cast<float>(sign | 0x7F800000u | (mantissa << 13));
        }
        if (exponent != 0u)
        {
            return std::bit_cast<float>(sign | ((exponent + 112u) << 23) | (mantissa << 13));
        }
        if (mantissa == 0u)
        {
            return std::bit_cast<float>(sign);
        }
        // Subnormal: normalise the mantissa into a float exponent.
        uint32_t float_exponent = 113u;
        while ((mantissa & 0x0400u) == 0u)
        {
            mantissa <<= 1;
            --float_exponent;
        }
        return std::bit_cast<float>(sign | (float_exponent << 23) | ((mantissa & 0x03FFu) << 13));
    }
} // namespace core::math
