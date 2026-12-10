# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_core PRIVATE
    audio.cpp
    audio.hpp
    audio_attenuation.cpp
    audio_attenuation.hpp
    audio_effects.cpp
    audio_effects.hpp
    audio_fft.cpp
    audio_fft.hpp
    audio_hrtf.cpp
    audio_hrtf.hpp
    audio_backend.hpp
    audio_settings.cpp
    audio_graph_voice.cpp
    audio_graph_voice.hpp
    audio_settings.hpp
    audio_speakers.cpp
    audio_speakers.hpp
    audio_spatial.cpp
    audio_spatial.hpp
    audio_clip.hpp
    audio_convolution.cpp
    audio_convolution.hpp
    audio_stream.cpp
    audio_stream.hpp
    audio_types.hpp
    ogg_audio.cpp
    ogg_audio.hpp
    wav.cpp
    wav.hpp
)
