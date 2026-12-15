// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_screens.hpp
 * @brief The UI's screen stack: menus and overlays pushed over the game's
 *        UI and over each other.
 *
 * A screen is a UI document instantiated in the persistent scene, under a
 * node of its own, on top of everything painted before it. A modal screen
 * (a pause menu, a dialog of its own) takes the input: while it is the top
 * modal screen, the pointer and the focus reach only it and the screens
 * pushed over it (@c ui_pointer::set_document_filter), the focus the
 * widgets had is put away and given back when it is popped, where the
 * navigation moves then (@c ui_pointer::restore_focus: a world panel
 * activated or left under the screen takes it or gives it up), and an input
 * context of its own (@c core::input::push_context) holds the game's
 * actions but the UI's navigation (@c ui_up ... @c ui_cancel). An overlay
 * (a notification, a HUD layer) takes the pointer with everything else
 * and blocks nothing.
 *
 * The engine owns one (@c engine_services::ui_screens); Lua reaches it as
 * @c ui.push_screen(path [, {modal = false}]) and @c ui.pop_screen().
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/ui/document.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/ui_instance.hpp>

namespace core
{
    struct input;
}

namespace runtime
{
    struct scene;
    struct ui_document_state;
    struct ui_pointer;

    /** @brief The screen stack (see the file comment). */
    class ALPHA_API ui_screens
    {
    public:
        ui_screens() = default;
        ~ui_screens();
        ui_screens(const ui_screens&) = delete;
        ui_screens& operator=(const ui_screens&) = delete;

        /**
         * @brief Pushes screens into @p target, steering @p pointer and
         *        @p input (either may be null), a label a document gives no
         *        font drawn in @p font.
         */
        void attach(scene& target, ui_pointer* pointer, core::input* input, std::string font = {});

        /** @brief Pops every screen and lets go of what @ref attach was given. */
        void detach();

        /**
         * @brief Pushes @p doc as a screen, @p modal or an overlay (see the
         *        file comment), and returns its instance; null when
         *        nothing is attached.
         */
        std::shared_ptr<ui_instance> push(const rendering_engine::ui::document& doc, bool modal = true);

        /** @brief Pushes the UI document at @p path; null, with @p error saying why, when it does not load. */
        std::shared_ptr<ui_instance> push_file(const std::string& path, bool modal, std::string& error);

        /** @brief Pops the top screen, giving back the focus a modal one put away; false when there is none. */
        bool pop();

        /** @brief How many screens are pushed. */
        std::size_t size() const noexcept
        {
            return m_screens.size();
        }

        /** @brief The top screen's instance; null for none. */
        std::shared_ptr<ui_instance> top() const;

        /** @brief Whether @p document takes input: one of the top modal screen or above it, or any with no modal one.
         */
        bool accepts(const ui_document_state& document) const;

    private:
        struct screen
        {
            std::shared_ptr<ui_instance> instance;
            node_handle root;
            bool modal{true};
            node_handle restore_focus;
            node_handle restore_panel;
            std::string context;
        };

        void steer();

        scene* m_scene{nullptr};
        ui_pointer* m_pointer{nullptr};
        core::input* m_input{nullptr};
        std::string m_font;
        std::vector<screen> m_screens;
        std::uint64_t m_pushed{0};
    };
} // namespace runtime
