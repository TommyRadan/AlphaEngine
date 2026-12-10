// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ddc_server_main.cpp
 * @brief @c alpha_ddc_server, a minimal derived data cache server for a team
 *        without a shared folder (assets/ddc_http.hpp).
 *
 * @code
 * alpha_ddc_server --root <dir> [--port <n>] [--token <token>] [--limit <MiB>] [--loopback]
 * @endcode
 *
 * Serves the store @c --root on @c --port (8558 by default) of every
 * interface, or of the loopback one with @c --loopback, answering only
 * requests that carry @c --token (else @c ALPHAENGINE_DDC_TOKEN; none
 * when both are unset), and keeps the store under @c --limit MiB (100 GiB by
 * default), trimming the entries used longest ago. A cook reaches it with
 * @c alpha_cook @c --ddc-shared @c http://<host>:<port>. Runs until stopped.
 */

#define LOG_CATEGORY "ddc"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <assets/ddc_http.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>

namespace
{
    constexpr const char* k_usage =
        "usage: alpha_ddc_server --root <dir> [--port <n>] [--token <token>] [--limit <MiB>] [--loopback]\n"
        "Serves the derived data cache store <dir> over HTTP on --port (8558) of every interface, or of the\n"
        "loopback one with --loopback, to requests carrying --token (else ALPHAENGINE_DDC_TOKEN), and keeps\n"
        "it under --limit MiB (100 GiB). alpha_cook reaches it with --ddc-shared http://<host>:<port>.\n";

    template<typename T>
    bool parse_number(std::string_view text, T& out)
    {
        return std::from_chars(text.data(), text.data() + text.size(), out).ec == std::errc{};
    }
} // namespace

int main(int argc, char** argv)
{
    std::filesystem::path root;
    unsigned port = 8558;
    std::optional<std::string> token;
    std::uint64_t limit_mib = 100 * 1024;
    bool loopback = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument{argv[i]};
        const bool has_value = i + 1 < argc;
        if (argument == "--root" && has_value)
        {
            root = core::os::utf8_path(argv[++i]);
        }
        else if (has_value && ((argument == "--port" && parse_number(argv[i + 1], port) && port <= 65535) ||
                               (argument == "--limit" && parse_number(argv[i + 1], limit_mib))))
        {
            ++i;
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
            std::fputs(k_usage, argument == "--help" || argument == "-h" ? stdout : stderr);
            return argument == "--help" || argument == "-h" ? 0 : 2;
        }
    }
    if (root.empty())
    {
        std::fputs(k_usage, stderr);
        return 2;
    }
    core::logging::init(argc, argv);
    if (!token.has_value())
    {
        token = core::os::environment_variable("ALPHAENGINE_DDC_TOKEN").value_or(std::string{});
    }
    assets::ddc_http_server server{root, *token, limit_mib << 20};
    std::string error;
    if (!server.listen(static_cast<std::uint16_t>(port), loopback, &error))
    {
        LOG_ERR("ddc server: cannot listen on port %u: %s", port, error.c_str());
        return 1;
    }
    LOG_INF("ddc server: serving %s on port %u%s%s",
            core::os::path_to_utf8(root).c_str(),
            static_cast<unsigned>(server.port()),
            loopback ? " (loopback only)" : "",
            token->empty() ? ", without a token" : "");
    for (;;)
    {
        server.serve_one(1000);
        core::logging::flush();
    }
}
