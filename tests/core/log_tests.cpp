// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/log.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using core::logging::verbosity;

    // What the capturing sink has been handed: the text, and how many writes and flushes brought it.
    struct capture
    {
        std::string text;
        int writes{0};
        int flushes{0};
    };

    // The logger keeps every added sink until it shuts down, so the test sink is added once and writes to
    // whichever capture a test points it at, or nowhere.
    capture* g_capture = nullptr;

    struct capture_sink : core::logging::sink
    {
        void write(std::string_view lines) override
        {
            if (g_capture != nullptr)
            {
                g_capture->text.append(lines);
                ++g_capture->writes;
            }
        }

        void flush() override
        {
            if (g_capture != nullptr)
            {
                ++g_capture->flushes;
            }
        }
    };

    // Points the test sink at a fresh capture and logs at info, unbuffered, for one test; undoes it all afterwards.
    struct captured_log
    {
        captured_log() : m_level{verbosity::info}
        {
            static const bool added = []
            {
                core::logging::add_sink(std::make_unique<capture_sink>());
                return true;
            }();
            (void)added;
            core::logging::set_buffered(false);
            g_capture = &lines;
        }

        ~captured_log()
        {
            core::logging::set_buffered(false);
            g_capture = nullptr;
        }

        captured_log(const captured_log&) = delete;
        captured_log& operator=(const captured_log&) = delete;
        captured_log(captured_log&&) = delete;
        captured_log& operator=(captured_log&&) = delete;

        capture lines;

    private:
        tests::scoped_log_level m_level;
    };

    void log(verbosity level, const char* text)
    {
        core::logging::message(level, "log_test", __FILE__, __LINE__, "%s", text);
    }

    bool contains(const std::string& text, std::string_view part)
    {
        return text.find(part) != std::string::npos;
    }

    // Clears the per-category overrides and restores the global level when a test ends.
    struct scoped_category_levels
    {
        scoped_category_levels() : m_level{core::logging::level()} {}

        ~scoped_category_levels()
        {
            core::logging::clear_category_levels();
        }

        scoped_category_levels(const scoped_category_levels&) = delete;
        scoped_category_levels& operator=(const scoped_category_levels&) = delete;
        scoped_category_levels(scoped_category_levels&&) = delete;
        scoped_category_levels& operator=(scoped_category_levels&&) = delete;

    private:
        tests::scoped_log_level m_level;
    };
} // namespace

TEST_CASE("log: an unbuffered line reaches the sinks and is flushed as it is logged")
{
    captured_log captured;
    log(verbosity::info, "first line");
    CHECK(contains(captured.lines.text, "first line"));
    CHECK(captured.lines.flushes >= 1);
}

TEST_CASE("log: buffered lines wait for a flush, and reach the sinks together")
{
    captured_log captured;
    core::logging::set_buffered(true);
    log(verbosity::info, "buffered one");
    log(verbosity::debug, "dropped by the level");
    log(verbosity::info, "buffered two");
    CHECK(captured.lines.text.empty());

    core::logging::flush();
    CHECK(contains(captured.lines.text, "buffered one"));
    CHECK(contains(captured.lines.text, "buffered two"));
    CHECK_FALSE(contains(captured.lines.text, "dropped by the level"));
    CHECK(captured.lines.writes == 1);
    CHECK(captured.lines.flushes == 1);
    CHECK(captured.lines.text.find("buffered one") < captured.lines.text.find("buffered two"));
}

TEST_CASE("log: a warning writes out everything buffered before it at once")
{
    captured_log captured;
    core::logging::set_buffered(true);
    log(verbosity::info, "before the warning");
    log(verbosity::warn, "the warning");
    CHECK(contains(captured.lines.text, "before the warning"));
    CHECK(contains(captured.lines.text, "the warning"));
    CHECK(captured.lines.flushes >= 1);

    log(verbosity::info, "after the warning");
    CHECK_FALSE(contains(captured.lines.text, "after the warning"));
}

TEST_CASE("log: turning buffering off writes out what was buffered")
{
    captured_log captured;
    core::logging::set_buffered(true);
    log(verbosity::info, "held back");
    core::logging::set_buffered(false);
    CHECK(contains(captured.lines.text, "held back"));
}

TEST_CASE("log: the crash path writes out the buffered lines")
{
    captured_log captured;
    core::logging::set_buffered(true);
    log(verbosity::info, "last words");
    core::logging::flush_after_crash();
    CHECK(contains(captured.lines.text, "last words"));
    CHECK(captured.lines.flushes >= 1);
}

TEST_CASE("log: a category override applies by name, whatever the address of the name")
{
    scoped_category_levels restore;
    core::logging::set_level(verbosity::info);
    core::logging::set_category_level("log_gpu", verbosity::trace);

    const std::string same_name{"log_gpu"};
    CHECK(core::logging::level_for("log_gpu") == verbosity::trace);
    CHECK(core::logging::level_for(same_name.c_str()) == verbosity::trace);
    CHECK(core::logging::level_for("log_other") == verbosity::info);
    // Looked up twice, so the second answer comes from the cache.
    CHECK(core::logging::level_for("log_gpu") == verbosity::trace);
    CHECK(core::logging::level_for("log_other") == verbosity::info);
    CHECK(core::logging::is_enabled(verbosity::trace, "log_gpu"));
    CHECK_FALSE(core::logging::is_enabled(verbosity::debug, "log_other"));
}

TEST_CASE("log: a cached category follows later changes to its override and to the global level")
{
    scoped_category_levels restore;
    core::logging::set_level(verbosity::info);
    core::logging::set_category_level("log_cached", verbosity::warn);
    CHECK(core::logging::level_for("log_cached") == verbosity::warn);
    CHECK(core::logging::level_for("log_plain") == verbosity::info);

    core::logging::set_category_level("log_cached", verbosity::debug);
    CHECK(core::logging::level_for("log_cached") == verbosity::debug);

    // A category with no override reads the global level, even when cached before the change.
    core::logging::set_level(verbosity::error);
    CHECK(core::logging::level_for("log_plain") == verbosity::error);

    core::logging::clear_category_levels();
    CHECK(core::logging::level_for("log_cached") == verbosity::error);
}

TEST_CASE("log: many categories resolve correctly past the size of the level cache")
{
    scoped_category_levels restore;
    core::logging::set_level(verbosity::info);
    core::logging::set_category_level("log_cat_7", verbosity::trace);

    std::vector<std::string> names;
    for (int i = 0; i < 200; ++i)
    {
        names.push_back("log_cat_" + std::to_string(i));
    }
    for (int round = 0; round < 2; ++round)
    {
        for (const std::string& name : names)
        {
            const verbosity expected = name == "log_cat_7" ? verbosity::trace : verbosity::info;
            CHECK(core::logging::level_for(name.c_str()) == expected);
        }
    }
}
