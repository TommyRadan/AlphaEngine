// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file math.hpp
 * @brief Vectors, matrices, quaternions, bounds and transforms (@c core::math, @c core::transform).
 *
 * @par Stability
 * Stable: changes only through deprecation (@c ALPHA_DEPRECATED), within a major version (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <core/math/math.hpp>
#include <core/math/transform.hpp>

namespace alpha
{
    /// Vectors, matrices, quaternions, bounds, curves and easing (core/math/math.hpp).
    namespace math = core::math;
    using core::transform;
} // namespace alpha
