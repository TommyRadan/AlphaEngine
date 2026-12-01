// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/command_stack.hpp>

#include <utility>

namespace editor
{
    bool command_stack::execute(std::unique_ptr<command> edit)
    {
        if (edit == nullptr || !edit->apply())
        {
            return false;
        }
        push(std::move(edit));
        return true;
    }

    void command_stack::record(std::unique_ptr<command> edit)
    {
        if (edit != nullptr)
        {
            push(std::move(edit));
        }
    }

    void command_stack::push(std::unique_ptr<command> edit)
    {
        // The redo branch goes, newest first, so a command that holds back
        // what a later one depends on outlives it.
        while (!m_undone.empty())
        {
            m_undone.pop_back();
        }
        m_done.push_back(entry{std::move(edit), m_next_id++});
        if (m_done.size() > m_limit)
        {
            // The state the dropped command led to becomes the base: undoing
            // everything kept still reads as that state, not as the empty one.
            m_base_state = m_done.front().id;
            m_done.erase(m_done.begin());
        }
    }

    bool command_stack::undo()
    {
        if (m_done.empty())
        {
            return false;
        }
        entry latest = std::move(m_done.back());
        m_done.pop_back();
        if (!latest.edit->revert())
        {
            // A command that cannot be reverted cannot be redone either; the
            // history before it is no longer reachable from here.
            m_base_state = m_next_id++;
            m_done.clear();
            return false;
        }
        m_undone.push_back(std::move(latest));
        return true;
    }

    bool command_stack::redo()
    {
        if (m_undone.empty())
        {
            return false;
        }
        entry next = std::move(m_undone.back());
        m_undone.pop_back();
        if (!next.edit->apply())
        {
            m_undone.clear();
            return false;
        }
        m_done.push_back(std::move(next));
        return true;
    }

    std::string command_stack::undo_label() const
    {
        return m_done.empty() ? std::string{} : m_done.back().edit->label();
    }

    std::string command_stack::redo_label() const
    {
        return m_undone.empty() ? std::string{} : m_undone.back().edit->label();
    }

    void command_stack::clear()
    {
        while (!m_undone.empty())
        {
            m_undone.pop_back();
        }
        while (!m_done.empty())
        {
            m_done.pop_back();
        }
        m_base_state = m_next_id++;
    }

    std::uint64_t command_stack::state() const noexcept
    {
        return m_done.empty() ? m_base_state : m_done.back().id;
    }
} // namespace editor
