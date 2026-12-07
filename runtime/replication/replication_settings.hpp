// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file replication_settings.hpp
 * @brief How often and how much a server replicates
 *        (runtime/replication/replication.hpp).
 */

#pragma once

namespace runtime::replication
{
    /**
     * @brief How often and how much a server replicates; a project's
     *        @c networking.replication_rate_hz and
     *        @c networking.replication_bytes_per_second, which the network
     *        hub hands the replicators a game makes through it.
     */
    struct replication_settings
    {
        /** @brief Snapshots a second to each client. */
        float rate_hz{20.0f};
        /**
         * @brief The bytes a second the snapshots to one client may take, over
         *        the transport's own overhead; each snapshot gets its share,
         *        and never more than an unreliable message carries.
         */
        int bytes_per_second{16000};
    };
} // namespace runtime::replication
