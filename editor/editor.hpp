// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file editor.hpp
 * @brief The debug editor: a Dear ImGui + ImGuizmo tool over the running
 *        engine (hierarchy, inspector and transform gizmo, console,
 *        render-target viewer, profiler, scene statistics, settings,
 *        post-processing and debug-visualisation (Helpers) panels), and the
 *        functions an executable registers it with.
 *
 * The editor is a client of the engine: it plugs into the engine's
 * extension points for tools (runtime/tool.hpp), reads and edits the world
 * through the @c runtime::tool_context it is handed, and draws through the
 * overlay renderer that context makes. Nothing in the engine includes this
 * module; an executable that wants the editor links it and registers it
 * with its application before @c app::application::run:
 * @ref add_overlay for the debug overlay over a game, @ref add_editor for
 * the standalone editor.
 *
 * The editor itself is a tools-build feature: ImGui and ImGuizmo are
 * linked, and @c ALPHAENGINE_HAS_IMGUI defined, in Debug and Development
 * alone (see the root CMakeLists.txt). Every translation unit that draws
 * compiles to nothing without that macro; the registration functions
 * compile in every configuration and say what a build without the tools
 * does.
 */

#pragma once

#include <memory>

#include <core/export.hpp>
#include <runtime/tool.hpp>

namespace app
{
    class application;
}

namespace editor
{
    /**
     * @brief Has @p application draw the debug overlay over the game it
     *        runs: the panels, without a main menu or a scene view, over the
     *        game's own cameras. Does nothing in a build without the tools,
     *        which runs the game alone.
     */
    ALPHA_API void add_overlay(app::application& application);

    /**
     * @brief Has @p application open its project under the standalone
     *        editor (@ref create_editor) instead of playing it. In a build
     *        without the tools the application then fails to start, saying
     *        so.
     */
    ALPHA_API void add_editor(app::application& application);

#ifdef ALPHAENGINE_HAS_IMGUI
    /**
     * @brief A new debug overlay, not yet brought up, as a tool the engine
     *        drives (@c runtime::engine::add_tool). The engine owns it from
     *        then on; all panel state lives in it.
     */
    ALPHA_API std::unique_ptr<runtime::tool> create_overlay();

    /**
     * @brief A new standalone editor, not yet brought up, as a tool the
     *        engine drives: the panels of @ref create_overlay plus a main
     *        menu, and a scene view through an editor camera of its own.
     *
     * It starts in edit mode (@c runtime::play_mode::edit): the game's clock
     * is paused, so no behaviour, physics or animation runs while the scene
     * is authored, and the scene renders through the editor camera, which
     * the viewport's fly controls move (hold the right mouse button: the
     * mouse looks, W/A/S/D move, Q/E go down / up, Shift goes faster).
     */
    ALPHA_API std::unique_ptr<runtime::tool> create_editor();
#endif
} // namespace editor
