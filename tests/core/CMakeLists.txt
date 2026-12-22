# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests of core/, one file per area; tests/CMakeLists.txt adds this
# directory.
target_sources(alpha_tests PRIVATE
    async_io_tests.cpp
    clipboard_tests.cpp
    dense_pool_tests.cpp
    double_math_tests.cpp
    ephemeris_tests.cpp
    event_bus_tests.cpp
    guid_tests.cpp
    half_tests.cpp
    input_simulation_tests.cpp
    input_tests.cpp
    job_pool_tests.cpp
    log_tests.cpp
    memory_tracking_tests.cpp
    os_tests.cpp
    pool_tests.cpp
    profiler_tests.cpp
    projection_tests.cpp
    settings_tests.cpp
    sha256_tests.cpp
    time_tests.cpp
    transform_tests.cpp
    type_key_tests.cpp
    vfs_tests.cpp
)

# The web build listens on no socket (cmake/web.cmake).
if(NOT EMSCRIPTEN)
    target_sources(alpha_tests PRIVATE
        tcp_socket_tests.cpp
    )
endif()

# The tests of the optional features the build has (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_tests PRIVATE
        audio_ambisonic_tests.cpp
        audio_attenuation_tests.cpp
        audio_convolution_tests.cpp
        audio_effects_tests.cpp
        audio_hrtf_tests.cpp
        audio_spatial_tests.cpp
        audio_speakers_tests.cpp
        audio_stream_tests.cpp
        audio_tests.cpp
        ogg_audio_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_NETWORKING)
    target_sources(alpha_tests PRIVATE
        net_transport_tests.cpp
    )
endif()
