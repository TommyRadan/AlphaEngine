// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file editor.hpp
 * @brief The debug editor: a Dear ImGui + ImGuizmo overlay over the
 *        running engine (hierarchy, inspector and transform gizmo,
 *        console, render-target viewer, profiler, scene statistics,
 *        settings, post-processing and debug-visualisation (Helpers)
 *        panels).
 *
 * The editor sits above @c runtime, @c rendering_engine and
 * @c platform: it reads and edits the world through the engine it is
 * handed, draws through the GPU device's @c gpu::overlay_renderer, and
 * sees the window's events through the event filter it installs
 * (@c platform::window::set_event_filter). Nothing below it includes
 * this module; the executable creates the editor and installs it on the
 * engine as its @ref runtime::overlay.
 *
 * Tools builds only: ImGui and ImGuizmo are linked, and
 * @c ALPHAENGINE_HAS_IMGUI defined, in Debug and Development alone (see
 * the root CMakeLists.txt). Every translation unit of the module
 * compiles to nothing without that macro, so a caller includes this
 * header and calls @ref create_overlay under the same guard.
 */

#pragma once

#include <memory>

#include <runtime/overlay.hpp>

namespace editor
{
    /**
     * @brief A new editor, not yet brought up, as the overlay the engine
     *        drives (@c runtime::engine::set_overlay). The engine owns it
     *        from then on; all panel state lives in it.
     */
    std::unique_ptr<runtime::overlay> create_overlay();

    /**
     * @brief A new standalone editor, not yet brought up, as the overlay
     *        the engine drives: the panels of @ref create_overlay plus a main
     *        menu, and a scene view through an editor camera of its own.
     *
     * It starts in edit mode: the game's clock is paused, so no behaviour,
     * physics or animation runs while the scene is authored, and the scene
     * renders through the editor camera, which the viewport's fly controls
     * move (hold the right mouse button: the mouse looks, W/A/S/D move,
     * Q/E go down / up, Shift goes faster). The @c AlphaEditor executable
     * installs it (@c app::launch_mode::editor).
     */
    std::unique_ptr<runtime::overlay> create_editor();
} // namespace editor
