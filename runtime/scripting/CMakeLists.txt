# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_world PRIVATE
    ai_bindings.cpp
    asset_bindings.cpp
    component_bindings.cpp
    content_bindings.cpp
    crowd_bindings.cpp
    debug_protocol.cpp
    debug_protocol.hpp
    event_bindings.cpp
    gameplay_bindings.cpp
    input_simulation_bindings.cpp
    localization_bindings.cpp
    lua_behavior.cpp
    lua_behavior.hpp
    lua_state.hpp
    material_bindings.cpp
    math_bindings.cpp
    render_bindings.cpp
    renderable_bindings.cpp
    save_bindings.cpp
    scene_bindings.cpp
    settings_bindings.cpp
    settings_bindings.hpp
    script_debugger.cpp
    script_debugger.hpp
    script_game_rules.hpp
    script_host.cpp
    script_host.hpp
    script_leaf.hpp
    streaming_bindings.cpp
    time_of_day_bindings.cpp
    ui_bindings.cpp
    wind_bindings.cpp
    world_bindings.cpp
)
# Lua's physics table, with the engine's physics.
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_world PRIVATE navigation_bindings.cpp physics_bindings.cpp)
endif()
# Lua's audio table, with the engine's audio.
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_world PRIVATE audio_bindings.cpp)
endif()
# Lua's net table, with the engine's networking.
if(ALPHAENGINE_WITH_NETWORKING)
    target_sources(alpha_world PRIVATE network_bindings.cpp)
endif()
