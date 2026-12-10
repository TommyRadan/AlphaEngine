// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "coordinator"

#include <assets/build_coordinator.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/log.hpp>

namespace assets
{
    namespace
    {
        std::int64_t steady_ns()
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
        }

        std::string json_response(int status, std::string_view reason, const nlohmann::json& body)
        {
            return http_response(status, reason, body.dump(), "application/json");
        }
    } // namespace

    std::string_view build_unit_state_name(build_unit_state state)
    {
        switch (state)
        {
        case build_unit_state::pending:
            return "pending";
        case build_unit_state::leased:
            return "leased";
        case build_unit_state::done:
            return "done";
        case build_unit_state::failed:
            return "failed";
        case build_unit_state::local:
            return "local";
        }
        return "pending";
    }

    std::optional<build_unit_state> parse_build_unit_state(std::string_view name)
    {
        for (const build_unit_state state : {build_unit_state::pending,
                                             build_unit_state::leased,
                                             build_unit_state::done,
                                             build_unit_state::failed,
                                             build_unit_state::local})
        {
            if (build_unit_state_name(state) == name)
            {
                return state;
            }
        }
        return std::nullopt;
    }

    std::uint64_t build_coordinator::register_worker(std::string tool, std::string version, double now)
    {
        const std::uint64_t id = m_next_id++;
        m_workers.emplace(id, worker{std::move(tool), std::move(version), now});
        return id;
    }

    bool build_coordinator::knows_worker(std::uint64_t worker) const
    {
        return m_workers.contains(worker);
    }

    std::uint64_t build_coordinator::submit(std::string tool, std::string version, std::vector<std::string> units)
    {
        const std::uint64_t id = m_next_id++;
        job made{std::move(tool), std::move(version), {}};
        made.units.reserve(units.size());
        for (std::string& payload : units)
        {
            made.units.push_back(unit{std::move(payload), {}, 0.0});
        }
        m_jobs.emplace(id, std::move(made));
        return id;
    }

    void build_coordinator::expire(double now)
    {
        for (auto& [id, job] : m_jobs)
        {
            for (std::size_t index = 0; index < job.units.size(); ++index)
            {
                unit& entry = job.units[index];
                if (entry.status.state == build_unit_state::leased && entry.lease_end <= now)
                {
                    LOG_INF("coordinator: unit %zu of job %llu was not completed in time; offered again",
                            index,
                            static_cast<unsigned long long>(id));
                    entry.status.state = build_unit_state::pending;
                }
            }
        }
    }

    std::optional<build_lease> build_coordinator::lease(std::uint64_t worker_id, double now)
    {
        const auto found = m_workers.find(worker_id);
        if (found == m_workers.end())
        {
            return std::nullopt;
        }
        found->second.last_seen = now;
        expire(now);
        // The jobs in the order they came: ids only grow.
        for (auto& [id, job] : m_jobs)
        {
            if (job.tool != found->second.tool || job.version != found->second.version)
            {
                continue;
            }
            for (std::size_t index = 0; index < job.units.size(); ++index)
            {
                unit& entry = job.units[index];
                if (entry.status.state == build_unit_state::pending)
                {
                    entry.status.state = build_unit_state::leased;
                    entry.lease_end = now + m_lease_seconds;
                    return build_lease{id, index, entry.payload};
                }
            }
        }
        return std::nullopt;
    }

    bool build_coordinator::complete(
        std::uint64_t worker_id, std::uint64_t job_id, std::size_t index, bool ok, std::string result)
    {
        const auto found = m_jobs.find(job_id);
        if (found == m_jobs.end() || index >= found->second.units.size())
        {
            return false;
        }
        if (const auto known = m_workers.find(worker_id); known != m_workers.end())
        {
            ++m_completed;
        }
        unit& entry = found->second.units[index];
        // A unit leased again after its lease ran out may be completed by its first worker; either output stands.
        if (entry.status.state == build_unit_state::leased || entry.status.state == build_unit_state::pending)
        {
            entry.status.state = ok ? build_unit_state::done : build_unit_state::failed;
            entry.status.result = std::move(result);
        }
        return true;
    }

    std::optional<std::size_t> build_coordinator::take(std::uint64_t job_id, double now)
    {
        expire(now);
        const auto found = m_jobs.find(job_id);
        if (found == m_jobs.end())
        {
            return std::nullopt;
        }
        for (std::size_t index = 0; index < found->second.units.size(); ++index)
        {
            unit& entry = found->second.units[index];
            if (entry.status.state == build_unit_state::pending)
            {
                entry.status.state = build_unit_state::local;
                return index;
            }
        }
        return std::nullopt;
    }

    std::optional<std::vector<build_unit_status>> build_coordinator::status(std::uint64_t job_id, double now)
    {
        expire(now);
        const auto found = m_jobs.find(job_id);
        if (found == m_jobs.end())
        {
            return std::nullopt;
        }
        std::vector<build_unit_status> states;
        states.reserve(found->second.units.size());
        for (const unit& entry : found->second.units)
        {
            states.push_back(entry.status);
        }
        return states;
    }

    bool build_coordinator::finish(std::uint64_t job_id)
    {
        return m_jobs.erase(job_id) > 0;
    }

    build_coordinator_server::build_coordinator_server(std::string token, double lease_seconds)
        : m_coordinator{lease_seconds}, m_token{std::move(token)}, m_start_ns{steady_ns()}
    {
    }

    bool build_coordinator_server::listen(std::uint16_t port, bool loopback, std::string* error)
    {
        return m_listener.listen(port, error, !loopback);
    }

    double build_coordinator_server::now() const
    {
        return static_cast<double>(steady_ns() - m_start_ns) * 1e-9;
    }

    bool build_coordinator_server::serve_one(int timeout_ms)
    {
        std::optional<core::os::tcp_connection> client = m_listener.accept(timeout_ms);
        if (!client.has_value())
        {
            m_coordinator.expire(now());
            return false;
        }
        const std::optional<http_message> request = read_http_message(*client, 10000, false);
        const std::optional<http_request_line> line =
            request.has_value() ? parse_http_request_line(request->head) : std::nullopt;
        if (!line.has_value())
        {
            client->send(http_response(400, "Bad Request"));
            return true;
        }
        if (!m_token.empty() && http_header_value(request->head, "authorization") != "Bearer " + m_token)
        {
            client->send(http_response(401, "Unauthorized"));
            return true;
        }
        const nlohmann::json body = nlohmann::json::parse(request->body, nullptr, false);
        if (line->method != "POST" || !body.is_object())
        {
            client->send(http_response(400, "Bad Request"));
            return true;
        }
        const std::string call = line->target.substr(line->target.rfind('/') + 1);
        const double time = now();
        try
        {
            if (call == "workers")
            {
                const std::string tool = body.at("tool").get<std::string>();
                const std::string version = body.at("version").get<std::string>();
                const std::uint64_t id = m_coordinator.register_worker(tool, version, time);
                LOG_INF("coordinator: worker %llu registered (%s, %s)",
                        static_cast<unsigned long long>(id),
                        tool.c_str(),
                        version.c_str());
                client->send(json_response(200, "OK", {{"worker", id}}));
            }
            else if (call == "jobs")
            {
                const std::string tool = body.at("tool").get<std::string>();
                const std::string version = body.at("version").get<std::string>();
                std::vector<std::string> units = body.at("units").get<std::vector<std::string>>();
                const std::size_t count = units.size();
                const std::uint64_t id = m_coordinator.submit(tool, version, std::move(units));
                LOG_INF("coordinator: job %llu of %zu units (%s, %s)",
                        static_cast<unsigned long long>(id),
                        count,
                        tool.c_str(),
                        version.c_str());
                client->send(json_response(200, "OK", {{"job", id}}));
            }
            else if (call == "lease")
            {
                const std::uint64_t worker = body.at("worker").get<std::uint64_t>();
                if (!m_coordinator.knows_worker(worker))
                {
                    client->send(http_response(404, "Not Found"));
                    return true;
                }
                const std::optional<build_lease> leased = m_coordinator.lease(worker, time);
                client->send(
                    leased.has_value()
                        ? json_response(
                              200, "OK", {{"job", leased->job}, {"unit", leased->unit}, {"payload", leased->payload}})
                        : http_response(204, "No Content"));
            }
            else if (call == "complete")
            {
                const bool known = m_coordinator.complete(body.at("worker").get<std::uint64_t>(),
                                                          body.at("job").get<std::uint64_t>(),
                                                          body.at("unit").get<std::size_t>(),
                                                          body.at("ok").get<bool>(),
                                                          body.value("result", std::string{}));
                client->send(known ? json_response(200, "OK", nlohmann::json::object())
                                   : http_response(404, "Not Found"));
            }
            else if (call == "take")
            {
                const std::uint64_t job = body.at("job").get<std::uint64_t>();
                const std::optional<std::size_t> taken = m_coordinator.take(job, time);
                client->send(taken.has_value() ? json_response(200, "OK", {{"unit", *taken}})
                                               : http_response(204, "No Content"));
            }
            else if (call == "status")
            {
                const std::optional<std::vector<build_unit_status>> states =
                    m_coordinator.status(body.at("job").get<std::uint64_t>(), time);
                if (!states.has_value())
                {
                    client->send(http_response(404, "Not Found"));
                    return true;
                }
                nlohmann::json units = nlohmann::json::array();
                for (const build_unit_status& state : *states)
                {
                    units.push_back({{"state", build_unit_state_name(state.state)}, {"result", state.result}});
                }
                client->send(json_response(200, "OK", {{"units", std::move(units)}}));
            }
            else if (call == "finish")
            {
                const bool known = m_coordinator.finish(body.at("job").get<std::uint64_t>());
                client->send(known ? json_response(200, "OK", nlohmann::json::object())
                                   : http_response(404, "Not Found"));
            }
            else
            {
                client->send(http_response(404, "Not Found"));
            }
        }
        catch (const nlohmann::json::exception&)
        {
            client->send(http_response(400, "Bad Request"));
        }
        return true;
    }

    build_coordinator_client::build_coordinator_client(http_url url, std::string token, int timeout_ms)
        : m_url{std::move(url)}, m_token{std::move(token)}, m_timeout_ms{timeout_ms}
    {
    }

    std::optional<http_reply> build_coordinator_client::post(std::string_view call, const std::string& body)
    {
        return http_request(m_url, "POST", "/" + std::string{call}, body, m_token, m_timeout_ms);
    }

    std::optional<std::uint64_t> build_coordinator_client::register_worker(std::string_view tool,
                                                                           std::string_view version)
    {
        const std::optional<http_reply> reply =
            post("workers", nlohmann::json{{"tool", tool}, {"version", version}}.dump());
        if (!reply.has_value() || reply->status != 200)
        {
            return std::nullopt;
        }
        const nlohmann::json body = nlohmann::json::parse(reply->body, nullptr, false);
        return body.is_object() && body.contains("worker") ? std::optional{body["worker"].get<std::uint64_t>()}
                                                           : std::nullopt;
    }

    std::optional<std::uint64_t> build_coordinator_client::submit(std::string_view tool,
                                                                  std::string_view version,
                                                                  const std::vector<std::string>& units)
    {
        const std::optional<http_reply> reply =
            post("jobs", nlohmann::json{{"tool", tool}, {"version", version}, {"units", units}}.dump());
        if (!reply.has_value() || reply->status != 200)
        {
            return std::nullopt;
        }
        const nlohmann::json body = nlohmann::json::parse(reply->body, nullptr, false);
        return body.is_object() && body.contains("job") ? std::optional{body["job"].get<std::uint64_t>()}
                                                        : std::nullopt;
    }

    build_coordinator_client::lease_answer build_coordinator_client::lease(std::uint64_t worker, build_lease& out)
    {
        const std::optional<http_reply> reply = post("lease", nlohmann::json{{"worker", worker}}.dump());
        if (!reply.has_value())
        {
            return lease_answer::unreachable;
        }
        if (reply->status == 404)
        {
            return lease_answer::unknown_worker;
        }
        if (reply->status != 200)
        {
            return lease_answer::none;
        }
        const nlohmann::json body = nlohmann::json::parse(reply->body, nullptr, false);
        if (!body.is_object() || !body.contains("job") || !body.contains("unit") || !body.contains("payload"))
        {
            return lease_answer::none;
        }
        out.job = body["job"].get<std::uint64_t>();
        out.unit = body["unit"].get<std::size_t>();
        out.payload = body["payload"].get<std::string>();
        return lease_answer::leased;
    }

    bool build_coordinator_client::complete(
        std::uint64_t worker, std::uint64_t job, std::size_t unit, bool ok, std::string_view result)
    {
        const std::optional<http_reply> reply = post(
            "complete",
            nlohmann::json{{"worker", worker}, {"job", job}, {"unit", unit}, {"ok", ok}, {"result", result}}.dump());
        return reply.has_value() && reply->status == 200;
    }

    bool build_coordinator_client::take(std::uint64_t job, std::size_t& unit, bool& reached)
    {
        const std::optional<http_reply> reply = post("take", nlohmann::json{{"job", job}}.dump());
        reached = reply.has_value();
        if (!reached || reply->status != 200)
        {
            return false;
        }
        const nlohmann::json body = nlohmann::json::parse(reply->body, nullptr, false);
        if (!body.is_object() || !body.contains("unit"))
        {
            return false;
        }
        unit = body["unit"].get<std::size_t>();
        return true;
    }

    std::optional<std::vector<build_unit_status>> build_coordinator_client::status(std::uint64_t job)
    {
        const std::optional<http_reply> reply = post("status", nlohmann::json{{"job", job}}.dump());
        if (!reply.has_value() || reply->status != 200)
        {
            return std::nullopt;
        }
        const nlohmann::json body = nlohmann::json::parse(reply->body, nullptr, false);
        if (!body.is_object() || !body.contains("units") || !body["units"].is_array())
        {
            return std::nullopt;
        }
        std::vector<build_unit_status> states;
        for (const nlohmann::json& entry : body["units"])
        {
            const std::optional<build_unit_state> state = parse_build_unit_state(entry.value("state", std::string{}));
            if (!state.has_value())
            {
                return std::nullopt;
            }
            states.push_back(build_unit_status{*state, entry.value("result", std::string{})});
        }
        return states;
    }

    bool build_coordinator_client::finish(std::uint64_t job)
    {
        const std::optional<http_reply> reply = post("finish", nlohmann::json{{"job", job}}.dump());
        return reply.has_value() && reply->status == 200;
    }

    distributed_job run_distributed_job(build_coordinator_client& client,
                                        std::string_view tool,
                                        std::string_view version,
                                        const std::vector<std::string>& payloads,
                                        unsigned int threads,
                                        const std::function<void(std::size_t)>& run_here)
    {
        distributed_job result;
        if (payloads.empty())
        {
            return result;
        }
        const std::optional<std::uint64_t> job = client.submit(tool, version, payloads);
        if (!job.has_value())
        {
            LOG_WRN("coordinator: %s cannot be reached; running every unit here", client.describe().c_str());
            return result;
        }
        result.submitted = true;
        LOG_INF("coordinator: job %llu of %zu units handed to %s",
                static_cast<unsigned long long>(*job),
                payloads.size(),
                client.describe().c_str());
        std::atomic<bool> finished{false};
        std::atomic<std::size_t> here{0};
        const auto work = [&]
        {
            while (!finished.load())
            {
                std::size_t unit = 0;
                bool reached = false;
                if (client.take(*job, unit, reached) && unit < payloads.size())
                {
                    run_here(unit);
                    ++here;
                    continue;
                }
                const std::optional<std::vector<build_unit_status>> states =
                    reached ? client.status(*job) : std::nullopt;
                if (!states.has_value() || std::none_of(states->begin(),
                                                        states->end(),
                                                        [](const build_unit_status& state) {
                                                            return state.state == build_unit_state::pending ||
                                                                   state.state == build_unit_state::leased;
                                                        }))
                {
                    finished = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{100});
            }
        };
        const unsigned int count = threads != 0 ? threads : std::max(1u, std::thread::hardware_concurrency());
        std::vector<std::thread> workers;
        for (unsigned int i = 1; i < count; ++i)
        {
            workers.emplace_back(work);
        }
        work();
        for (std::thread& worker : workers)
        {
            worker.join();
        }
        result.here = here.load();
        if (const std::optional<std::vector<build_unit_status>> states = client.status(*job); states.has_value())
        {
            for (const build_unit_status& state : *states)
            {
                result.by_workers += state.state == build_unit_state::done ? 1 : 0;
                result.failed += state.state == build_unit_state::failed ? 1 : 0;
            }
        }
        else
        {
            LOG_WRN("coordinator: %s went out of reach; the rest runs here", client.describe().c_str());
        }
        LOG_INF("coordinator: job %llu: %zu units made by workers, %zu here, %zu failed on a worker",
                static_cast<unsigned long long>(*job),
                result.by_workers,
                result.here,
                result.failed);
        client.finish(*job);
        return result;
    }

    void run_build_worker(build_coordinator_client& client,
                          std::string_view tool,
                          std::string_view version,
                          std::size_t exit_after,
                          const std::function<bool(const std::string& payload, std::string& error)>& run)
    {
        std::optional<std::uint64_t> id;
        std::size_t leased = 0;
        bool waiting = false;
        for (;;)
        {
            core::logging::flush();
            if (!id.has_value())
            {
                id = client.register_worker(tool, version);
                if (!id.has_value())
                {
                    if (!waiting)
                    {
                        LOG_WRN("worker: the coordinator %s cannot be reached; trying again",
                                client.describe().c_str());
                        waiting = true;
                    }
                    std::this_thread::sleep_for(std::chrono::seconds{1});
                    continue;
                }
                waiting = false;
                LOG_INF("worker: worker %llu of %s at %s (%s)",
                        static_cast<unsigned long long>(*id),
                        std::string{tool}.c_str(),
                        client.describe().c_str(),
                        std::string{version}.c_str());
            }
            build_lease lease;
            switch (client.lease(*id, lease))
            {
            case build_coordinator_client::lease_answer::leased:
                break;
            case build_coordinator_client::lease_answer::none:
                std::this_thread::sleep_for(std::chrono::milliseconds{200});
                continue;
            case build_coordinator_client::lease_answer::unknown_worker:
                id.reset();
                continue;
            case build_coordinator_client::lease_answer::unreachable:
                std::this_thread::sleep_for(std::chrono::seconds{1});
                continue;
            }
            if (exit_after != 0 && ++leased >= exit_after)
            {
                LOG_WRN("worker: leaving unit %zu of job %llu without completing it, as --exit-after asks",
                        lease.unit,
                        static_cast<unsigned long long>(lease.job));
                core::logging::flush();
                std::_Exit(3);
            }
            std::string error;
            const bool ok = run(lease.payload, error);
            if (!ok)
            {
                LOG_ERR("worker: unit %zu of job %llu: %s",
                        lease.unit,
                        static_cast<unsigned long long>(lease.job),
                        error.c_str());
            }
            client.complete(*id, lease.job, lease.unit, ok, error);
        }
    }
} // namespace assets
