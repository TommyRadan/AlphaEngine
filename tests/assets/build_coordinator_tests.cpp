// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <assets/build_coordinator.hpp>

namespace
{
    // A coordinator on a free loopback port, answering on a thread of its own until the test ends.
    struct running_coordinator
    {
        running_coordinator(const std::string& token, double lease_seconds) : server{token, lease_seconds}
        {
            std::string error;
            REQUIRE_MESSAGE(server.listen(0, true, &error), error);
            thread = std::thread{[this]
                                 {
                                     while (!stop.load())
                                     {
                                         server.serve_one(20);
                                     }
                                 }};
        }

        ~running_coordinator()
        {
            stop.store(true);
            thread.join();
        }

        running_coordinator(const running_coordinator&) = delete;
        running_coordinator& operator=(const running_coordinator&) = delete;

        assets::http_url url() const
        {
            return assets::http_url{"127.0.0.1", server.port(), "/build"};
        }

        assets::build_coordinator_server server;
        std::atomic<bool> stop{false};
        std::thread thread;
    };

    std::vector<assets::build_unit_state> states_of(const std::vector<assets::build_unit_status>& statuses)
    {
        std::vector<assets::build_unit_state> states;
        for (const assets::build_unit_status& status : statuses)
        {
            states.push_back(status.state);
        }
        return states;
    }
} // namespace

TEST_CASE("build coordinator: a worker leases the units of its tool and version in order and completes them")
{
    using assets::build_unit_state;
    assets::build_coordinator coordinator{30.0};
    const std::uint64_t worker = coordinator.register_worker("alpha_shaderc", "1.0 tools", 0.0);
    const std::uint64_t other_version = coordinator.register_worker("alpha_shaderc", "1.1 tools", 0.0);
    const std::uint64_t other_tool = coordinator.register_worker("alpha_cook", "1.0 tools", 0.0);
    CHECK(coordinator.knows_worker(worker));
    CHECK_FALSE(coordinator.knows_worker(9999));
    CHECK_FALSE(coordinator.lease(9999, 0.0).has_value());

    const std::uint64_t job = coordinator.submit("alpha_shaderc", "1.0 tools", {"a", "b"});
    CHECK_FALSE(coordinator.lease(other_version, 1.0).has_value());
    CHECK_FALSE(coordinator.lease(other_tool, 1.0).has_value());

    const std::optional<assets::build_lease> first = coordinator.lease(worker, 1.0);
    REQUIRE(first.has_value());
    CHECK(first->job == job);
    CHECK(first->unit == 0);
    CHECK(first->payload == "a");
    const std::optional<assets::build_lease> second = coordinator.lease(worker, 1.0);
    REQUIRE(second.has_value());
    CHECK(second->unit == 1);
    CHECK(second->payload == "b");
    CHECK_FALSE(coordinator.lease(worker, 1.0).has_value());
    CHECK(states_of(*coordinator.status(job, 1.0)) ==
          std::vector<build_unit_state>{build_unit_state::leased, build_unit_state::leased});

    CHECK(coordinator.complete(worker, job, 0, true, ""));
    CHECK(coordinator.complete(worker, job, 1, false, "it does not compile"));
    CHECK_FALSE(coordinator.complete(worker, job, 2, true, ""));
    CHECK_FALSE(coordinator.complete(worker, job + 100, 0, true, ""));
    const std::vector<assets::build_unit_status> done = *coordinator.status(job, 2.0);
    CHECK(states_of(done) == std::vector<build_unit_state>{build_unit_state::done, build_unit_state::failed});
    CHECK(done[1].result == "it does not compile");
    CHECK(coordinator.completed() == 2);

    CHECK(coordinator.finish(job));
    CHECK_FALSE(coordinator.finish(job));
    CHECK_FALSE(coordinator.status(job, 2.0).has_value());
}

TEST_CASE("build coordinator: a lease that runs out makes its unit pending for another worker or the sender")
{
    using assets::build_unit_state;
    assets::build_coordinator coordinator{10.0};
    const std::uint64_t lost = coordinator.register_worker("tool", "v", 0.0);
    const std::uint64_t other = coordinator.register_worker("tool", "v", 0.0);
    const std::uint64_t job = coordinator.submit("tool", "v", {"a", "b"});

    REQUIRE(coordinator.lease(lost, 0.0).has_value());
    // Within the lease the unit stays the first worker's.
    const std::optional<assets::build_lease> next = coordinator.lease(other, 5.0);
    REQUIRE(next.has_value());
    CHECK(next->unit == 1);
    CHECK_FALSE(coordinator.lease(other, 9.0).has_value());

    // Past it, the unit is offered again.
    const std::optional<assets::build_lease> again = coordinator.lease(other, 10.5);
    REQUIRE(again.has_value());
    CHECK(again->unit == 0);

    // A unit leased again may still be completed by its first worker; the first result stands.
    CHECK(coordinator.complete(lost, job, 0, true, ""));
    CHECK(coordinator.complete(other, job, 0, false, "late"));
    CHECK(coordinator.status(job, 11.0)->at(0).state == build_unit_state::done);

    // The second unit's lease runs out too, and the sender takes it to compile itself.
    const std::optional<std::size_t> taken = coordinator.take(job, 16.0);
    REQUIRE(taken.has_value());
    CHECK(*taken == 1);
    CHECK_FALSE(coordinator.take(job, 16.0).has_value());
    CHECK(coordinator.status(job, 16.0)->at(1).state == build_unit_state::local);
    // A worker's late result leaves a unit the sender took as it is.
    CHECK(coordinator.complete(other, job, 1, true, ""));
    CHECK(coordinator.status(job, 16.0)->at(1).state == build_unit_state::local);
    CHECK_FALSE(coordinator.take(job + 100, 16.0).has_value());
}

TEST_CASE("build coordinator: workers and a sender over HTTP, with a token, share out a job")
{
    using assets::build_unit_state;
    running_coordinator running{"secret", 60.0};
    assets::build_coordinator_client sender{running.url(), "secret"};
    assets::build_coordinator_client worker{running.url(), "secret"};
    assets::build_coordinator_client stranger{running.url(), "wrong"};

    CHECK_FALSE(stranger.register_worker("tool", "v").has_value());
    const std::optional<std::uint64_t> id = worker.register_worker("tool", "v");
    REQUIRE(id.has_value());
    const std::optional<std::uint64_t> job = sender.submit("tool", "v", {R"({"unit":0})", "second", "third"});
    REQUIRE(job.has_value());

    assets::build_lease lease;
    REQUIRE(worker.lease(*id, lease) == assets::build_coordinator_client::lease_answer::leased);
    CHECK(lease.job == *job);
    CHECK(lease.unit == 0);
    CHECK(lease.payload == R"({"unit":0})");
    CHECK(worker.complete(*id, lease.job, lease.unit, true, ""));
    REQUIRE(worker.lease(*id, lease) == assets::build_coordinator_client::lease_answer::leased);
    CHECK(worker.complete(*id, lease.job, lease.unit, false, "no"));
    CHECK(worker.lease(*id + 100, lease) == assets::build_coordinator_client::lease_answer::unknown_worker);

    std::size_t unit = 0;
    bool reached = false;
    REQUIRE(sender.take(*job, unit, reached));
    CHECK(reached);
    CHECK(unit == 2);
    CHECK_FALSE(sender.take(*job, unit, reached));
    CHECK(reached);
    CHECK(worker.lease(*id, lease) == assets::build_coordinator_client::lease_answer::none);

    const std::optional<std::vector<assets::build_unit_status>> states = sender.status(*job);
    REQUIRE(states.has_value());
    CHECK(states_of(*states) ==
          std::vector<build_unit_state>{build_unit_state::done, build_unit_state::failed, build_unit_state::local});
    CHECK(states->at(1).result == "no");
    CHECK(sender.finish(*job));
    CHECK_FALSE(sender.status(*job).has_value());
}

TEST_CASE("build coordinator: a client of a coordinator that does not answer reports it unreachable")
{
    std::uint16_t port = 0;
    {
        // A port that was free a moment ago, with nothing listening on it now.
        assets::build_coordinator_server server{"", 60.0};
        REQUIRE(server.listen(0, true));
        port = server.port();
    }
    assets::build_coordinator_client client{assets::http_url{"127.0.0.1", port, ""}, "", 500};
    CHECK_FALSE(client.register_worker("tool", "v").has_value());
    assets::build_lease lease;
    CHECK(client.lease(1, lease) == assets::build_coordinator_client::lease_answer::unreachable);
    std::size_t unit = 0;
    bool reached = true;
    CHECK_FALSE(client.take(1, unit, reached));
    CHECK_FALSE(reached);
}
