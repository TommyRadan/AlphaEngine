# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_render PRIVATE
    ambient_light.cpp
    ambient_light.hpp
    area_light_sampling.cpp
    area_light_sampling.hpp
    atmosphere.cpp
    atmosphere.hpp
    baked_lighting.cpp
    baked_lighting.hpp
    directional_light.cpp
    directional_light.hpp
    disc_light.cpp
    disc_light.hpp
    environment_probe.cpp
    environment_probe.hpp
    light.cpp
    light.hpp
    light_clusters.cpp
    light_clusters.hpp
    light_selection.cpp
    light_selection.hpp
    lightmap_baker.cpp
    lightmap_baker.hpp
    ltc.cpp
    ltc.hpp
    ltc_tables.hpp
    packed_lights.cpp
    packed_lights.hpp
    point_light.cpp
    point_light.hpp
    procedural_sky.cpp
    procedural_sky.hpp
    reflection_probe_atlas.cpp
    reflection_probe_atlas.hpp
    reflection_probes.cpp
    reflection_probes.hpp
    rect_light.cpp
    rect_light.hpp
    shading_tables.cpp
    shading_tables.hpp
    spot_light.cpp
    spot_light.hpp
    tube_light.cpp
    tube_light.hpp
)
