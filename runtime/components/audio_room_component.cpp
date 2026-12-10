// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/audio_room_component.hpp>

#include <algorithm>
#include <cmath>

runtime::audio_reverb_zone_component::config runtime::audio_room_component::reverb_zone() const
{
    audio_reverb_zone_component::config zone;
    zone.shape = reverb_zone_shape::box;
    zone.half_extents = m_config.half_extents;
    zone.blend_distance = m_config.blend_distance;
    zone.preset = m_config.preset;
    zone.custom = m_config.custom;
    zone.bus = m_config.bus;
    return zone;
}

void runtime::audio_portal_component::set_open(float open) noexcept
{
    m_config.open = std::isfinite(open) ? std::clamp(open, 0.0f, 1.0f) : 0.0f;
}
