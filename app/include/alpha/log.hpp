// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file log.hpp
 * @brief The log: @c LOG_TRC ... @c LOG_FTL (core/log.hpp). Define @c LOG_CATEGORY before the first include to log
 * under a category of the game's own.
 *
 * @par Stability
 * Stable: changes only through deprecation (@c ALPHA_DEPRECATED), within a major version (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <core/log.hpp>

namespace alpha
{
    /// The log's levels and sinks; game code logs through the @c LOG_* macros.
    namespace logging = core::logging;
} // namespace alpha
