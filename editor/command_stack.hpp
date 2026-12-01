// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file command_stack.hpp
 * @brief The editor's undo / redo history: @ref editor::command, one
 *        undoable edit, and @ref editor::command_stack, the history of them.
 *
 * Device-free and ImGui-free: it compiles in every configuration and the
 * unit tests drive it directly. The commands the editor records are in
 * @c scene_commands.hpp.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor
{
    /**
     * @brief One undoable edit.
     *
     * @ref apply makes the edit (again), @ref revert undoes it; the history
     * calls them alternately, starting with @ref apply for a command that
     * is executed through it, or with @ref revert for one that was applied
     * before it was recorded (@ref command_stack::record). Each returns
     * false when it could not act, its node being gone, say; the history
     * then drops the command.
     */
    struct command
    {
        command() = default;
        command(const command&) = delete;
        command& operator=(const command&) = delete;
        command(command&&) = delete;
        command& operator=(command&&) = delete;
        virtual ~command() = default;

        /** @brief What the edit does, for the Edit menu ("Move Cube"). */
        virtual std::string label() const = 0;

        /** @brief Makes the edit. */
        virtual bool apply() = 0;

        /** @brief Undoes the edit. */
        virtual bool revert() = 0;
    };

    /**
     * @brief The undo / redo history of the edits made in the editor.
     *
     * Executing or recording a command drops every command that was undone
     * (the redo branch) and pushes it; @ref undo reverts the latest and
     * moves it onto the redo branch, @ref redo applies it again. At most
     * @ref limit commands are kept: the oldest is dropped past it. A
     * command is destroyed when it leaves the history, which is where a
     * command that holds something back for an undo (a deleted node) lets
     * it go.
     *
     * The history also says which state the edits are in: @ref state names
     * the state its applied commands produce — each command recorded gets
     * a number of its own, and the state is the latest applied command's,
     * or 0 with none applied — so undoing back to a saved state reads as
     * the same state again (@ref mark_saved, @ref is_dirty).
     */
    class command_stack
    {
    public:
        /** @brief The default number of commands kept. */
        static constexpr std::size_t default_limit = 512;

        command_stack() : command_stack{default_limit} {}

        /** @brief A history that keeps at most @p limit commands (at least one). */
        explicit command_stack(std::size_t limit) : m_limit{limit > 0 ? limit : 1} {}

        /**
         * @brief Applies @p edit and records it; false, with nothing
         *        recorded, when it could not be applied.
         */
        bool execute(std::unique_ptr<command> edit);

        /** @brief Records @p edit, which its caller has already applied. */
        void record(std::unique_ptr<command> edit);

        /** @brief Reverts the latest applied command; false when there is none or it could not be reverted. */
        bool undo();

        /** @brief Applies the latest undone command again; false when there is none or it could not be applied. */
        bool redo();

        bool can_undo() const noexcept
        {
            return !m_done.empty();
        }

        bool can_redo() const noexcept
        {
            return !m_undone.empty();
        }

        /** @brief The label of what @ref undo would revert, empty when nothing. */
        std::string undo_label() const;

        /** @brief The label of what @ref redo would apply, empty when nothing. */
        std::string redo_label() const;

        std::size_t undo_count() const noexcept
        {
            return m_done.size();
        }

        std::size_t redo_count() const noexcept
        {
            return m_undone.size();
        }

        std::size_t limit() const noexcept
        {
            return m_limit;
        }

        /** @brief Drops every command; the state reads as a new one, which is not the saved one. */
        void clear();

        /** @brief The state the applied commands produce (see the class notes). */
        std::uint64_t state() const noexcept;

        /** @brief Marks the current @ref state as the one last saved. */
        void mark_saved() noexcept
        {
            m_saved_state = state();
        }

        /** @brief True when the current @ref state is not the one last saved. */
        bool is_dirty() const noexcept
        {
            return state() != m_saved_state;
        }

    private:
        struct entry
        {
            std::unique_ptr<command> edit;
            std::uint64_t id{0};
        };

        void push(std::unique_ptr<command> edit);

        std::vector<entry> m_done;
        std::vector<entry> m_undone;
        std::size_t m_limit;
        std::uint64_t m_next_id{1};
        // The state of an empty history once commands were dropped past it,
        // so the base state of the history never reads as an earlier one.
        std::uint64_t m_base_state{0};
        std::uint64_t m_saved_state{0};
    };
} // namespace editor
