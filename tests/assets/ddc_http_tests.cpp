// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <assets/cook.hpp>
#include <assets/ddc_http.hpp>
#include <assets/derived_data_cache.hpp>
#include <core/log.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A server on a free loopback port, answering on a thread of its own until the test ends.
    struct running_server
    {
        running_server(const std::filesystem::path& root, const std::string& token)
            : server{root, token, assets::derived_data_cache::default_limit}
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

        ~running_server()
        {
            stop.store(true);
            thread.join();
        }

        running_server(const running_server&) = delete;
        running_server& operator=(const running_server&) = delete;

        assets::http_url url() const
        {
            return assets::http_url{"127.0.0.1", server.port(), "/team"};
        }

        assets::ddc_http_server server;
        std::atomic<bool> stop{false};
        std::thread thread;
    };

    std::vector<std::byte> bytes_of(const std::string& text)
    {
        std::vector<std::byte> out;
        for (const char c : text)
        {
            out.push_back(static_cast<std::byte>(c));
        }
        return out;
    }
} // namespace

TEST_CASE("ddc http: a URL splits into its host, port and base path")
{
    const std::optional<assets::http_url> full = assets::parse_http_url("http://cache.studio:9000/ddc/main/");
    REQUIRE(full.has_value());
    CHECK(full->host == "cache.studio");
    CHECK(full->port == 9000);
    CHECK(full->base == "/ddc/main");
    const std::optional<assets::http_url> plain = assets::parse_http_url("http://10.0.0.5");
    REQUIRE(plain.has_value());
    CHECK(plain->port == 80);
    CHECK(plain->base.empty());
    CHECK_FALSE(assets::parse_http_url("https://cache.studio").has_value());
    CHECK_FALSE(assets::parse_http_url("http://:80").has_value());
    CHECK_FALSE(assets::parse_http_url("http://cache.studio:99999").has_value());
}

TEST_CASE("ddc http: what one machine puts on the server another gets, and a wrong token is refused")
{
    tests::temporary_directory directory;
    running_server running{directory.path() / "server", "secret"};
    assets::derived_data_key key_builder{"texture", 1};
    key_builder.add("source", "pixels");
    const std::string key = key_builder.finish();

    assets::http_ddc_remote writer_remote{running.url(), "secret"};
    assets::derived_data_cache writer{directory.path() / "first"};
    writer.set_remote(&writer_remote);
    REQUIRE(writer.put(key, bytes_of("cooked once")));

    assets::http_ddc_remote reader_remote{running.url(), "secret"};
    assets::derived_data_cache reader{directory.path() / "second"};
    reader.set_remote(&reader_remote);
    CHECK(reader.get(key) == bytes_of("cooked once"));
    CHECK(reader.shared_hits() == 1);
    // Kept locally from then on.
    CHECK(std::filesystem::exists(directory.path() / "second" / key.substr(0, 2) / key));

    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    assets::http_ddc_remote intruder_remote{running.url(), "guess"};
    assets::derived_data_cache intruder{directory.path() / "third"};
    intruder.set_remote(&intruder_remote);
    CHECK_FALSE(intruder.get(key).has_value());
    CHECK_FALSE(intruder.put(key, bytes_of("poison")));
    CHECK(running.server.refused() == 2);
    CHECK(reader.get(key) == bytes_of("cooked once"));

    // A server that is not there is a miss, not a failure of the cook.
    assets::http_ddc_remote nowhere{assets::http_url{"127.0.0.1", 1, ""}, "", 500};
    assets::derived_data_cache lonely{directory.path() / "fourth"};
    lonely.set_remote(&nowhere);
    CHECK_FALSE(lonely.get(key).has_value());
}

TEST_CASE("ddc http: a cook with an empty local store and a warm server has no misses")
{
    tests::temporary_directory directory;
    running_server running{directory.path() / "server", ""};
    const std::filesystem::path fixture =
        std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "cook_determinism";
    const auto cook = [&](const std::string& local, const std::string& name)
    {
        assets::http_ddc_remote remote{running.url(), ""};
        assets::derived_data_cache cache{directory.path() / local};
        cache.set_remote(&remote);
        assets::cook_report report;
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(
            fixture, directory.path() / name, &report, assets::cook_options{.frozen = true, .cache = &cache}));
        return report;
    };
    const assets::cook_report cold = cook("first", "cold");
    CHECK(cold.cache_misses > 0);
    const assets::cook_report warm = cook("second", "warm");
    CHECK(warm.cache_misses == 0);
    CHECK(warm.cache_hits == cold.cache_misses);
}
