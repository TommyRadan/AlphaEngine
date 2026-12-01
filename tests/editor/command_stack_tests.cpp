// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <editor/command_stack.hpp>

namespace
{
    // Adds an amount to a shared counter; logs its destruction.
    class add_command final : public editor::command
    {
    public:
        add_command(int& total, int amount, std::vector<int>* destroyed = nullptr)
            : m_total{total}, m_amount{amount}, m_destroyed{destroyed}
        {
        }

        ~add_command() override
        {
            if (m_destroyed != nullptr)
            {
                m_destroyed->push_back(m_amount);
            }
        }

        add_command(const add_command&) = delete;
        add_command& operator=(const add_command&) = delete;
        add_command(add_command&&) = delete;
        add_command& operator=(add_command&&) = delete;

        std::string label() const override
        {
            return "Add " + std::to_string(m_amount);
        }

        bool apply() override
        {
            m_total += m_amount;
            return true;
        }

        bool revert() override
        {
            m_total -= m_amount;
            return true;
        }

    private:
        int& m_total;
        int m_amount;
        std::vector<int>* m_destroyed;
    };

    // A command whose target is gone: it can neither apply nor revert.
    class stale_command final : public editor::command
    {
    public:
        std::string label() const override
        {
            return "Stale";
        }

        bool apply() override
        {
            return false;
        }

        bool revert() override
        {
            return false;
        }
    };
} // namespace

TEST_CASE("command stack: execute applies, undo reverts and redo applies again, newest first")
{
    int total = 0;
    editor::command_stack history;
    CHECK_FALSE(history.can_undo());
    CHECK_FALSE(history.undo());

    CHECK(history.execute(std::make_unique<add_command>(total, 1)));
    CHECK(history.execute(std::make_unique<add_command>(total, 10)));
    CHECK(total == 11);
    CHECK(history.undo_label() == "Add 10");

    CHECK(history.undo());
    CHECK(total == 1);
    CHECK(history.redo_label() == "Add 10");
    CHECK(history.undo());
    CHECK(total == 0);
    CHECK_FALSE(history.can_undo());
    CHECK(history.redo_count() == 2);

    CHECK(history.redo());
    CHECK(history.redo());
    CHECK(total == 11);
    CHECK_FALSE(history.redo());
}

TEST_CASE("command stack: a recorded command was applied by its caller and is reverted first")
{
    int total = 5;
    editor::command_stack history;
    history.record(std::make_unique<add_command>(total, 5));
    CHECK(total == 5);
    CHECK(history.undo());
    CHECK(total == 0);
}

TEST_CASE("command stack: a new edit drops the redo branch and destroys its commands")
{
    int total = 0;
    std::vector<int> destroyed;
    editor::command_stack history;
    history.execute(std::make_unique<add_command>(total, 1, &destroyed));
    history.execute(std::make_unique<add_command>(total, 2, &destroyed));
    history.execute(std::make_unique<add_command>(total, 3, &destroyed));
    history.undo();
    history.undo();
    CHECK(destroyed.empty());

    history.execute(std::make_unique<add_command>(total, 7, &destroyed));
    // Newest first, so a command outlives any undone one that came after it.
    CHECK(destroyed == std::vector<int>{2, 3});
    CHECK_FALSE(history.can_redo());
    CHECK(total == 8);
}

TEST_CASE("command stack: the oldest command is dropped past the limit")
{
    int total = 0;
    editor::command_stack history{2};
    history.execute(std::make_unique<add_command>(total, 1));
    history.execute(std::make_unique<add_command>(total, 2));
    history.execute(std::make_unique<add_command>(total, 4));
    CHECK(history.undo_count() == 2);
    history.undo();
    history.undo();
    CHECK_FALSE(history.undo());
    CHECK(total == 1);
}

TEST_CASE("command stack: a command that cannot act is dropped instead of recorded or kept")
{
    int total = 0;
    editor::command_stack history;
    CHECK_FALSE(history.execute(std::make_unique<stale_command>()));
    CHECK_FALSE(history.can_undo());

    history.execute(std::make_unique<add_command>(total, 1));
    history.record(std::make_unique<stale_command>());
    CHECK_FALSE(history.undo());
    // What came before the stale command can no longer be reached either.
    CHECK_FALSE(history.can_undo());
    CHECK_FALSE(history.can_redo());
    CHECK(total == 1);
}

TEST_CASE("command stack: the dirty state follows the saved state through undo and redo")
{
    int total = 0;
    editor::command_stack history;
    CHECK_FALSE(history.is_dirty());

    history.execute(std::make_unique<add_command>(total, 1));
    CHECK(history.is_dirty());
    history.mark_saved();
    CHECK_FALSE(history.is_dirty());

    history.execute(std::make_unique<add_command>(total, 2));
    CHECK(history.is_dirty());
    history.undo();
    CHECK_FALSE(history.is_dirty());
    history.undo();
    CHECK(history.is_dirty());
    history.redo();
    CHECK_FALSE(history.is_dirty());

    // A different edit from the saved state is a different state.
    history.undo();
    history.execute(std::make_unique<add_command>(total, 1));
    CHECK(history.is_dirty());

    history.clear();
    CHECK(history.is_dirty());
    history.mark_saved();
    CHECK_FALSE(history.is_dirty());
}
