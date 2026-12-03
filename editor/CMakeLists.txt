# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The editor. Every translation unit that draws compiles to nothing unless
# ALPHAENGINE_HAS_IMGUI is defined (the tools configurations, Debug and
# Development; see the root CMakeLists.txt, which links ImGui and ImGuizmo
# for those only); the device-free logic beneath the panels (the editor
# camera's controller, the undo history, the scene commands, the scene
# files, the asset files, the asset catalog, the import settings, the play
# session, the prefab edits and the UI designer's document) compiles in
# every configuration, and the unit tests build on it.
target_sources(alpha_editor PRIVATE
    asset_browser_panel.cpp
    asset_catalog.cpp
    asset_catalog.hpp
    asset_files.cpp
    asset_files.hpp
    asset_placement.cpp
    command_stack.cpp
    command_stack.hpp
    console_panel.cpp
    debug_visuals.cpp
    document.cpp
    editor.cpp
    editor.hpp
    editor_camera.cpp
    editor_camera.hpp
    editor_layer.hpp
    edits.cpp
    fps_overlay.cpp
    gizmo.cpp
    helpers_panel.cpp
    hierarchy_panel.cpp
    import_settings.cpp
    import_settings.hpp
    inspector_panel.cpp
    memory_panel.cpp
    play.cpp
    prefab_edits.cpp
    prefab_edits.hpp
    play_session.cpp
    play_session.hpp
    post_panel.cpp
    profiler_panel.cpp
    render_targets_panel.cpp
    scene_commands.cpp
    scene_commands.hpp
    scene_files.cpp
    scene_files.hpp
    scene_panel.cpp
    settings_panel.cpp
    standalone.cpp
    thumbnails.cpp
    timeline_panel.cpp
    ui_designer.cpp
    ui_designer.hpp
    ui_designer_panel.cpp
)

# The editor's runners: the entry points alpha_add_game() gives a game's
# executable (see cmake/AlphaEngineGame.cmake) that adds one of the
# editor's tools, the debug overlay (OVERLAY) or the standalone editor
# (EDITOR). Each includes <alpha/application.hpp> and the editor's
# registration header, editor/editor.hpp, alone.
target_sources(alpha_overlay_runner PRIVATE
    runner/overlay_main.cpp
)
target_sources(alpha_editor_runner PRIVATE
    runner/editor_main.cpp
)
