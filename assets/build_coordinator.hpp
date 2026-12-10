// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file build_coordinator.hpp
 * @brief The build coordinator: hands the units of a build tool's job (a
 *        shader variant of @c alpha_shaderc's table) to workers running the
 *        same tool build on other machines, which @c alpha_build_coordinator
 *        serves over HTTP.
 *
 * Built into the build tools alone, never into the engine. A unit is an
 * opaque payload its tool reads (JSON); its output does not travel through
 * the coordinator but through the derived data cache's shared store
 * (assets/derived_data_cache.hpp), under the key the tool computes from
 * the unit's inputs, so the coordinator only tracks who does what:
 * - a worker registers with its tool and version (@ref build_coordinator::register_worker),
 *   and is handed only units of jobs of the same tool and version;
 * - a sender submits a job of units (@ref build_coordinator::submit) and
 *   reads their states (@ref build_coordinator::status);
 * - a worker leases a pending unit (@ref build_coordinator::lease) and
 *   reports it done or failed (@ref build_coordinator::complete); a lease
 *   not completed within the lease time, its worker gone, makes the unit
 *   pending again for another worker;
 * - the sender takes a pending unit to run itself (@ref build_coordinator::take),
 *   so what no worker takes runs where the job came from.
 *
 * Over HTTP (assets/build_http.hpp) every call is a @c POST of a JSON
 * object to @c <base>/<call> answering a JSON object: @c /workers
 * (@c tool, @c version → @c worker), @c /jobs (@c tool, @c version,
 * @c units → @c job), @c /lease (@c worker → @c job, @c unit, @c payload;
 * @c 204 when there is none, @c 404 for a worker the coordinator does not
 * know, which registers again), @c /complete (@c worker, @c job, @c unit,
 * @c ok, @c result), @c /take (@c job → @c unit; @c 204 when none is
 * pending), @c /status (@c job → @c units, each a @c state and a
 * @c result) and @c /finish (@c job). With a token set on the server, a
 * request without @c "Authorization: Bearer <token>" answers @c 401.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/build_http.hpp>
#include <core/os/tcp_socket.hpp>

namespace assets
{
    /** @brief Where a unit of a job stands. */
    enum class build_unit_state
    {
        /** @brief Waiting for a worker, or for the sender to take it. */
        pending,
        /** @brief A worker leased it and has not reported it yet. */
        leased,
        /** @brief A worker made its output. */
        done,
        /** @brief A worker could not make its output; the sender runs it itself to report why. */
        failed,
        /** @brief The sender took it to run itself. */
        local,
    };

    /** @brief The name of @p state as the protocol writes it. */
    std::string_view build_unit_state_name(build_unit_state state);

    /** @brief The state named @p name, or @c std::nullopt. */
    std::optional<build_unit_state> parse_build_unit_state(std::string_view name);

    /** @brief A unit's state and what its worker said of it (an error, for a failed one). */
    struct build_unit_status
    {
        build_unit_state state{build_unit_state::pending};
        std::string result;
    };

    /** @brief A unit a worker leased. */
    struct build_lease
    {
        std::uint64_t job{0};
        std::size_t unit{0};
        std::string payload;
    };

    /** @brief The coordinator's bookkeeping, with no network: times are seconds on any clock that only goes forward. */
    class build_coordinator
    {
    public:
        /** @brief Leases last @p lease_seconds before their unit is pending again. */
        explicit build_coordinator(double lease_seconds = 60.0) noexcept : m_lease_seconds{lease_seconds} {}

        /** @brief Registers a worker of @p tool at @p version and returns its id. */
        std::uint64_t register_worker(std::string tool, std::string version, double now);

        /** @brief Whether @p worker is registered. */
        bool knows_worker(std::uint64_t worker) const;

        /** @brief Submits a job of @p units for workers of @p tool at @p version and returns its id. */
        std::uint64_t submit(std::string tool, std::string version, std::vector<std::string> units);

        /**
         * @brief Leases @p worker the first pending unit of the oldest job of
         *        its tool and version, after making the units whose lease ran
         *        out pending again; @c std::nullopt when there is none.
         */
        std::optional<build_lease> lease(std::uint64_t worker, double now);

        /**
         * @brief Records that @p worker made unit @p unit of @p job (@p ok)
         *        or could not, saying @p result; false for a job or unit that
         *        does not exist. A unit already done, failed or taken by the
         *        sender keeps its state.
         */
        bool complete(std::uint64_t worker, std::uint64_t job, std::size_t unit, bool ok, std::string result);

        /** @brief Gives the sender of @p job its first pending unit to run itself, or @c std::nullopt. */
        std::optional<std::size_t> take(std::uint64_t job, double now);

        /** @brief The state of every unit of @p job, or @c std::nullopt for a job that does not exist. */
        std::optional<std::vector<build_unit_status>> status(std::uint64_t job, double now);

        /** @brief Forgets @p job; false when it does not exist. */
        bool finish(std::uint64_t job);

        /** @brief Makes every unit whose lease ran out by @p now pending again. */
        void expire(double now);

        /** @brief Units completed by workers since construction, done or failed. */
        std::size_t completed() const noexcept
        {
            return m_completed;
        }

    private:
        struct worker
        {
            std::string tool;
            std::string version;
            double last_seen{0.0};
        };

        struct unit
        {
            std::string payload;
            build_unit_status status;
            double lease_end{0.0};
        };

        struct job
        {
            std::string tool;
            std::string version;
            std::vector<unit> units;
        };

        double m_lease_seconds;
        std::uint64_t m_next_id{1};
        std::map<std::uint64_t, worker> m_workers;
        std::map<std::uint64_t, job> m_jobs;
        std::size_t m_completed{0};
    };

    /** @brief A @ref build_coordinator served over HTTP (see the file comment). */
    class build_coordinator_server
    {
    public:
        /** @brief Serves requests carrying @p token (any request when it is empty), with leases of @p lease_seconds. */
        build_coordinator_server(std::string token, double lease_seconds);

        /** @brief Listens on @p port (0 for a free one) of every interface, or of the loopback one with @p loopback. */
        bool listen(std::uint16_t port, bool loopback, std::string* error = nullptr);

        /** @brief The port it listens on. */
        std::uint16_t port() const noexcept
        {
            return m_listener.port();
        }

        /** @brief Waits at most @p timeout_ms for a client and answers its request; false when none came. */
        bool serve_one(int timeout_ms);

        /** @brief The bookkeeping it serves. */
        const build_coordinator& coordinator() const noexcept
        {
            return m_coordinator;
        }

    private:
        // Seconds since construction.
        double now() const;

        build_coordinator m_coordinator;
        std::string m_token;
        core::os::tcp_listener m_listener;
        std::int64_t m_start_ns{0};
    };

    /** @brief A tool's side of the protocol: a sender's and a worker's calls to a coordinator. */
    class build_coordinator_client
    {
    public:
        /** @brief The coordinator at @p url, sent @p token when it is not empty, each wait bounded by @p timeout_ms. */
        build_coordinator_client(http_url url, std::string token, int timeout_ms = 10000);

        /** @brief Registers as a worker of @p tool at @p version; its id, or @c std::nullopt. */
        std::optional<std::uint64_t> register_worker(std::string_view tool, std::string_view version);

        /** @brief Submits a job of @p units; its id, or @c std::nullopt. */
        std::optional<std::uint64_t>
        submit(std::string_view tool, std::string_view version, const std::vector<std::string>& units);

        /** @brief What a lease call answered. */
        enum class lease_answer
        {
            /** @brief A unit was leased. */
            leased,
            /** @brief No unit is pending. */
            none,
            /** @brief The coordinator does not know the worker: register again. */
            unknown_worker,
            /** @brief The coordinator could not be reached. */
            unreachable,
        };

        /** @brief Leases @p worker a unit into @p out. */
        lease_answer lease(std::uint64_t worker, build_lease& out);

        /** @brief Reports a leased unit made (@p ok) or not, saying @p result; false when it did not arrive. */
        bool complete(std::uint64_t worker, std::uint64_t job, std::size_t unit, bool ok, std::string_view result);

        /**
         * @brief Takes a pending unit of @p job to run here into @p unit;
         *        false when none is pending or the coordinator could not be
         *        reached (@p reached says which).
         */
        bool take(std::uint64_t job, std::size_t& unit, bool& reached);

        /** @brief The states of @p job's units, or @c std::nullopt. */
        std::optional<std::vector<build_unit_status>> status(std::uint64_t job);

        /** @brief Forgets @p job; false when it did not arrive. */
        bool finish(std::uint64_t job);

        /** @brief The coordinator's URL as text. */
        std::string describe() const
        {
            return describe_http_url(m_url);
        }

    private:
        // The answer to a POST of @p body to @p call, or std::nullopt when the coordinator could not be reached.
        std::optional<http_reply> post(std::string_view call, const std::string& body);

        http_url m_url;
        std::string m_token;
        int m_timeout_ms;
    };
    /** @brief What @ref run_distributed_job did. */
    struct distributed_job
    {
        /** @brief Whether the coordinator took the job; when it did not, nothing ran. */
        bool submitted{false};
        /** @brief Units a worker made. */
        std::size_t by_workers{0};
        /** @brief Units taken to run here. */
        std::size_t here{0};
        /** @brief Units a worker could not make. */
        std::size_t failed{0};
    };

    /**
     * @brief A sender's side of a job: submits @p payloads as a job of @p tool
     *        at @p version through @p client, then, on @p threads threads (the
     *        hardware's when 0), takes the units no worker has taken and has
     *        @p run_here run each by its index, until every unit is made,
     *        failed or taken, or the coordinator is out of reach; then forgets
     *        the job. What it made goes where the tool's units put it (the
     *        derived data cache), which is how the caller reads it.
     */
    distributed_job run_distributed_job(build_coordinator_client& client,
                                        std::string_view tool,
                                        std::string_view version,
                                        const std::vector<std::string>& payloads,
                                        unsigned int threads,
                                        const std::function<void(std::size_t)>& run_here);

    /**
     * @brief A worker's side: registers with the coordinator @p client reaches
     *        as a worker of @p tool at @p version and runs the units it leases,
     *        one at a time, with @p run (which answers whether the unit was
     *        made and, when it was not, why), until the process is stopped;
     *        registers again when the coordinator forgets it, and waits while
     *        it is out of reach. With @p exit_after, exits on leasing that many
     *        units without completing the last, as a worker that dies does.
     */
    [[noreturn]] void run_build_worker(build_coordinator_client& client,
                                       std::string_view tool,
                                       std::string_view version,
                                       std::size_t exit_after,
                                       const std::function<bool(const std::string& payload, std::string& error)>& run);
} // namespace assets
