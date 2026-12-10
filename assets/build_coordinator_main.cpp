// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file build_coordinator_main.cpp
 * @brief @c alpha_build_coordinator, the build coordinator
 *        (assets/build_coordinator.hpp): hands the units of the build
 *        tools' jobs to the workers that register with it.
 *
 * @code
 * alpha_build_coordinator [--port <n>] [--token <token>] [--lease <seconds>] [--loopback]
 * @endcode
 *
 * Serves on @c --port (8559) of every interface, or of the loopback one
 * with @c --loopback, to requests carrying @c --token (else
 * @c ALPHAENGINE_BUILD_COORDINATOR_TOKEN; none, any request), and offers a
 * unit again when its worker has not completed it within @c --lease
 * seconds (60). A worker is a build tool run as one (@c alpha_shaderc
 * @c --worker @c http://<host>:<port>), a sender a build tool given the
 * coordinator (@c alpha_shaderc @c --coordinator @c http://<host>:<port>);
 * both reach the same shared derived data cache, through which the units'
 * outputs travel. Runs until it is stopped.
 */

#define LOG_CATEGORY "coordinator"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <assets/build_coordinator.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>

namespace
{
    constexpr const char* k_usage =
        "usage: alpha_build_coordinator [--port <n>] [--token <token>] [--lease <seconds>] [--loopback]\n"
        "Hands the units of the build tools' jobs to the workers that register with it, over HTTP on --port\n"
        "(8559) of every interface, or of the loopback one with --loopback, to requests carrying --token\n"
        "(else ALPHAENGINE_BUILD_COORDINATOR_TOKEN). A unit whose worker has not completed it within --lease\n"
        "seconds (60) is offered again. Workers run as `alpha_shaderc --worker http://<host>:<port>`, senders\n"
        "as `alpha_shaderc --coordinator http://<host>:<port>`, all of them with the same --ddc-shared store.\n";
} // namespace

int main(int argc, char** argv)
{
    unsigned port = 8559;
    std::optional<std::string> token;
    double lease_seconds = 60.0;
    bool loopback = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument{argv[i]};
        const bool has_value = i + 1 < argc;
        if (argument == "--port" && has_value)
        {
            const std::string_view value{argv[++i]};
            if (std::from_chars(value.data(), value.data() + value.size(), port).ec != std::errc{} || port > 65535)
            {
                std::fputs(k_usage, stderr);
                return 2;
            }
        }
        else if (argument == "--lease" && has_value)
        {
            const std::string_view value{argv[++i]};
            unsigned seconds = 0;
            if (std::from_chars(value.data(), value.data() + value.size(), seconds).ec != std::errc{} || seconds == 0)
            {
                std::fputs(k_usage, stderr);
                return 2;
            }
            lease_seconds = seconds;
        }
        else if (argument == "--token" && has_value)
        {
            token = argv[++i];
        }
        else if (argument == "--loopback")
        {
            loopback = true;
        }
        else
        {
            const bool help = argument == "--help" || argument == "-h";
            std::fputs(k_usage, help ? stdout : stderr);
            return help ? 0 : 2;
        }
    }
    core::logging::init(argc, argv);
    if (!token.has_value())
    {
        token = core::os::environment_variable("ALPHAENGINE_BUILD_COORDINATOR_TOKEN").value_or(std::string{});
    }
    assets::build_coordinator_server server{*token, lease_seconds};
    std::string error;
    if (!server.listen(static_cast<std::uint16_t>(port), loopback, &error))
    {
        LOG_ERR("coordinator: cannot listen on port %u: %s", port, error.c_str());
        return 1;
    }
    LOG_INF("coordinator: serving on port %u%s%s, leases of %.0f s",
            static_cast<unsigned>(server.port()),
            loopback ? " (loopback only)" : "",
            token->empty() ? ", without a token" : "",
            lease_seconds);
    for (;;)
    {
        server.serve_one(1000);
        core::logging::flush();
    }
}
