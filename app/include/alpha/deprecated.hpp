// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file deprecated.hpp
 * @brief @c ALPHA_DEPRECATED(msg), the mark of a part of the API that is on its way out (core/deprecated.hpp).
 *
 * @par Stability
 * Stable: changes only through deprecation (@c ALPHA_DEPRECATED), within a major version (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 * Code that uses a deprecated part compiles with a warning naming what
 * replaces it; app/CLAUDE.md has the policy for deprecating and removing
 * API.
 */

#pragma once

#include <core/deprecated.hpp>
