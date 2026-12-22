# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_core PRIVATE
    clipboard.cpp
    clipboard.hpp
    dense_pool.hpp
    deprecated.hpp
    ephemeris.cpp
    ephemeris.hpp
    event.hpp
    guid.cpp
    guid.hpp
    event_engine.cpp
    event_engine.hpp
    hash.hpp
    input.cpp
    input.hpp
    input_simulation.cpp
    input_simulation.hpp
    job_pool.cpp
    job_pool.hpp
    log.cpp
    log.hpp
    memory_tracking.cpp
    memory_tracking.hpp
    pool.hpp
    profiler.cpp
    profiler.hpp
    settings.cpp
    settings.hpp
    settings_parse.cpp
    settings_parse.hpp
    settings_registry.cpp
    settings_registry.hpp
    settings_sources.cpp
    settings_sources.hpp
    sha256.cpp
    sha256.hpp
    spsc_queue.hpp
    string_id.cpp
    string_id.hpp
    subscription.cpp
    subscription.hpp
    time.cpp
    time.hpp
    timer.cpp
    timer.hpp
    type_key.cpp
    type_key.hpp
    tween.hpp
    version.cpp
    version.hpp
)

# The mixer, with the engine's audio (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    add_subdirectory(audio)
endif()
# The network transport, with the engine's networking.
if(ALPHAENGINE_WITH_NETWORKING)
    add_subdirectory(net)
endif()
add_subdirectory(math)
add_subdirectory(os)
add_subdirectory(vfs)
