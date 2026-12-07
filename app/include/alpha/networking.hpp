// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file networking.hpp
 * @brief The network transport: a server and its clients exchanging reliable and unreliable messages over
 *        encrypted UDP connections, with simulated network conditions and per-connection statistics
 *        (@c core::net, core/net/transport.hpp), and the engine's network hub, which makes them with the project's
 *        networking settings and updates them every frame (@c alpha::network_hub, runtime/networking.hpp; a game
 *        reaches it as @c engine_services::network).
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <alpha/config.hpp>

#if !ALPHA_WITH_NETWORKING
#error "<alpha/networking.hpp>: this build of the engine has no networking (ALPHAENGINE_WITH_NETWORKING is off)"
#endif

#include <core/net/transport.hpp>
#include <runtime/networking.hpp>

namespace alpha
{
    /// The network transport: @c net::server, @c net::client, their settings, messages and statistics.
    namespace net = core::net;
    using runtime::network_hub;
    using runtime::network_totals;
} // namespace alpha
