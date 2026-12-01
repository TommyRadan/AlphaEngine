// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <rendering_engine/passes/pass_view_state.hpp>

namespace
{
    namespace re = rendering_engine;

    // Records its destruction in the log it was handed, under its name.
    struct logged_state final : re::pass_view_state
    {
        logged_state(std::vector<std::string>& log, std::string name) : log(&log), name(std::move(name)) {}

        ~logged_state() override
        {
            log->push_back(name);
        }

        logged_state(const logged_state&) = delete;
        logged_state& operator=(const logged_state&) = delete;

        std::vector<std::string>* log;
        std::string name;
        int value{0};
    };

    struct other_state final : re::pass_view_state
    {
        int value{0};
    };

    // Two passes' identities, as a pass's address keys its states.
    int first_pass = 0;
    int second_pass = 0;
} // namespace

TEST_CASE("pass view state: a pass gets the same state back each time it asks")
{
    std::vector<std::string> log;
    re::pass_view_states states;

    logged_state& made = states.get<logged_state>(&first_pass, log, "first");
    made.value = 7;
    logged_state& again = states.get<logged_state>(&first_pass, log, "ignored");
    CHECK(&again == &made);
    CHECK(again.value == 7);
    CHECK(again.name == "first");
    CHECK(states.size() == 1);
    CHECK(states.find<logged_state>(&first_pass) == &made);
}

TEST_CASE("pass view state: passes and state types are kept apart")
{
    std::vector<std::string> log;
    re::pass_view_states states;

    logged_state& first = states.get<logged_state>(&first_pass, log, "first");
    logged_state& second = states.get<logged_state>(&second_pass, log, "second");
    other_state& other = states.get<other_state>(&first_pass);
    CHECK(&first != &second);
    CHECK(states.size() == 3);
    CHECK(states.find<other_state>(&first_pass) == &other);
    CHECK(states.find<other_state>(&second_pass) == nullptr);
}

TEST_CASE("pass view state: dropping a pass destroys only its states")
{
    std::vector<std::string> log;
    re::pass_view_states states;

    states.get<logged_state>(&first_pass, log, "first");
    states.get<logged_state>(&second_pass, log, "second");
    states.get<other_state>(&first_pass);
    states.drop(&first_pass);
    CHECK(log == std::vector<std::string>{"first"});
    CHECK(states.size() == 1);
    CHECK(states.find<logged_state>(&first_pass) == nullptr);
    CHECK(states.find<other_state>(&first_pass) == nullptr);
    CHECK(states.find<logged_state>(&second_pass) != nullptr);
}

TEST_CASE("pass view state: the states go in the reverse of the order they were made in")
{
    std::vector<std::string> log;
    {
        re::pass_view_states states;
        states.get<logged_state>(&first_pass, log, "first");
        states.get<logged_state>(&second_pass, log, "second");
    }
    CHECK(log == std::vector<std::string>{"second", "first"});
}
