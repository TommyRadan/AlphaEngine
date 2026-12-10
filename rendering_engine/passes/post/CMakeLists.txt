# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_render PRIVATE
    auto_exposure_pass.cpp
    auto_exposure_pass.hpp
    bloom_pass.cpp
    bloom_pass.hpp
    depth_of_field.cpp
    depth_of_field.hpp
    depth_of_field_pass.cpp
    depth_of_field_pass.hpp
    display_output_pass.cpp
    display_output_pass.hpp
    distance_field_debug_pass.cpp
    distance_field_debug_pass.hpp
    film_effects.cpp
    film_effects.hpp
    fsr2_constants.cpp
    fsr2_constants.hpp
    fsr2_pass.cpp
    fsr2_pass.hpp
    fullscreen_triangle.hpp
    fxaa_pass.cpp
    fxaa_pass.hpp
    lens_flare.cpp
    lens_flare.hpp
    light_cluster_heatmap_pass.cpp
    light_cluster_heatmap_pass.hpp
    motion_blur_pass.cpp
    motion_blur_pass.hpp
    reactive_mask_pass.cpp
    reactive_mask_pass.hpp
    taa_pass.cpp
    taa_pass.hpp
    taa_resolve_math.cpp
    taa_resolve_math.hpp
    temporal_upscaler.cpp
    temporal_upscaler.hpp
    tonemap_pass.cpp
    tonemap_pass.hpp
    variable_rate_shading_pass.cpp
    variable_rate_shading_pass.hpp
    velocity_pass.cpp
    velocity_pass.hpp
    volumetric_fog_pass.cpp
    volumetric_fog_pass.hpp
)
