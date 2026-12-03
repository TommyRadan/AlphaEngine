// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_designer.hpp
 * @brief The UI designer's document: the UI document open in it, its file,
 *        the selected widget, the edits to its tree and their undo history,
 *        and what lies under a point of the canvas.
 *
 * Device-free and ImGui-free, so the unit tests edit, save and reopen
 * documents with no engine; the UI Designer panel (@c ui_designer_panel.cpp)
 * draws it and turns clicks and drags into its calls.
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/math/vec2.hpp>
#include <rendering_engine/ui/document.hpp>

namespace editor
{
    /** @brief A widget's place in a document: indices from the top-level list down. */
    using widget_path = std::vector<std::size_t>;

    /**
     * @brief One UI document being designed, with its selection and its undo
     *        history.
     *
     * Every change goes through @ref modify (or one of the edits built on
     * it), which records the document as it was before the first change
     * since the last @ref settle; the panel settles once no widget is held,
     * so a drag across many frames undoes as one step, as the scene
     * editor's continuous edits do.
     */
    class ui_designer
    {
    public:
        /** @brief Starts an empty, unsaved document, with no history. */
        void reset();

        /**
         * @brief Opens the UI document @p path (read through the VFS) in
         *        place of the one open now, with no history.
         * @return false, with @p error saying why and the open document
         *         kept, when it cannot be read.
         */
        bool open(const std::string& path, std::string& error);

        /** @brief Writes the document to its file; false, with @p error, when it has none or cannot be written. */
        bool save(std::string& error);

        /** @brief Writes the document to @p path (through the VFS) and makes it the document's file. */
        bool save_as(const std::string& path, std::string& error);

        /** @brief The file the document came from or was saved to; empty for a new one. */
        const std::string& path() const noexcept
        {
            return m_path;
        }

        /** @brief The document as it is now. */
        const rendering_engine::ui::document& doc() const noexcept
        {
            return m_doc;
        }

        /** @brief Whether the document changed since it was opened or last saved. */
        bool is_dirty() const noexcept
        {
            return m_state != m_saved_state;
        }

        /**
         * @brief The document, to change: records it for undo first unless a
         *        change is already open (see @ref settle).
         */
        rendering_engine::ui::document& modify();

        /** @brief Ends the open change, so the next @ref modify starts a new undo step. */
        void settle() noexcept
        {
            m_open_change = false;
        }

        bool can_undo() const noexcept
        {
            return !m_undo.empty();
        }

        bool can_redo() const noexcept
        {
            return !m_redo.empty();
        }

        /** @brief Puts the document back as it was before the last change; the selection goes if it is gone. */
        void undo();

        /** @brief Makes the last undone change again. */
        void redo();

        /** @brief The selected widget's path; empty for none. */
        const widget_path& selection() const noexcept
        {
            return m_selection;
        }

        /** @brief Selects the widget at @p path, or nothing for an empty or unknown path. */
        void select(const widget_path& path);

        /** @brief The selected widget, or @c nullptr. */
        const rendering_engine::ui::widget* selected() const;

        /**
         * @brief Adds a widget of @p kind with a name of its own, as the last
         *        child of the selected widget (top level when none is
         *        selected), and selects it.
         */
        void add_widget(rendering_engine::ui::widget_kind kind);

        /** @brief Removes the selected widget with its children. */
        void remove_selected();

        /** @brief Adds a copy of the selected widget, renamed, right after it, and selects the copy. */
        void duplicate_selected();

        /** @brief Moves the selected widget @p delta places among its siblings (clamped); false when it did not move.
         */
        bool move_selected(int delta);

        /**
         * @brief Moves the widget at @p from to be child @p index of the
         *        widget at @p parent (the top level for an empty path),
         *        clamped to its children, and selects it there.
         * @return false (nothing changed) when either path is unknown or
         *         @p parent is @p from or lies below it.
         */
        bool move_widget(const widget_path& from, const widget_path& parent, std::size_t index);

        /**
         * @brief Renames the selected widget.
         * @return false, with @p error, when @p name is empty or another
         *         widget has it.
         */
        bool rename_selected(const std::string& name, std::string& error);

        /** @brief A name no widget of the document has: @p base followed by the first free number. */
        std::string unique_name(std::string_view base) const;

        /**
         * @brief The topmost widget (last in paint order) that draws at
         *        @p point (UI pixels) on a drawable @p drawable_size pixels
         *        large, inside its clip: a panel's or a group's rect, or the
         *        box a label reserves; nothing when none does.
         */
        std::optional<widget_path> hit_test(const core::math::vec2& drawable_size, const core::math::vec2& point) const;

    private:
        rendering_engine::ui::document m_doc;
        std::string m_path;
        widget_path m_selection;
        std::vector<rendering_engine::ui::document> m_undo;
        std::vector<rendering_engine::ui::document> m_redo;
        bool m_open_change{false};
        // Numbers the document's states, so the dirty state survives undo back to the saved one.
        std::size_t m_state{0};
        std::size_t m_next_state{1};
        std::size_t m_saved_state{0};
        std::vector<std::size_t> m_undo_states;
        std::vector<std::size_t> m_redo_states;
    };
} // namespace editor
