// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_perception.cpp
 * @brief Registers the AI perception components (with the engine's physics).
 *
 * - @c "perception": how its node sees (range, field of view, eye height,
 *   the layers that block sight) and hears, how long it remembers, how
 *   often it looks and the blackboard keys it writes; @c "perceivable": the
 *   height a seer looks at; what is perceived is not saved.
 */

#include <runtime/components/component_types_areas.hpp>

#include <cstdint>
#include <string>

#include <runtime/components/perception_component.hpp>
#include <runtime/reflection.hpp>

namespace
{
    // A member of a perception component's settings, read and written through them.
    template<typename V>
    void add_perception_field(runtime::type_builder<runtime::perception_component>& type,
                              std::string name,
                              V runtime::perception_settings::*member)
    {
        type.field(
            std::move(name),
            [member](const runtime::perception_component& c) { return c.settings().*member; },
            [member](runtime::perception_component& c, const V& value)
            {
                runtime::perception_settings settings = c.settings();
                settings.*member = value;
                c.set_settings(std::move(settings));
            });
    }

    void register_perception(runtime::type_registry& registry)
    {
        using settings = runtime::perception_settings;
        auto perception = registry.register_component<runtime::perception_component>("perception");
        add_perception_field(perception, "sight_range", &settings::sight_range);
        add_perception_field(perception, "sight_angle", &settings::sight_angle);
        add_perception_field(perception, "eye_height", &settings::eye_height);
        add_perception_field(perception, "hearing_range", &settings::hearing_range);
        add_perception_field(perception, "memory_seconds", &settings::memory_seconds);
        add_perception_field(perception, "update_interval", &settings::update_interval);
        perception.field(
            "sight_layers",
            [](const runtime::perception_component& c) { return static_cast<int64_t>(c.settings().sight_layers); },
            [](runtime::perception_component& c, int64_t value)
            {
                runtime::perception_settings changed = c.settings();
                changed.sight_layers = static_cast<std::uint32_t>(value);
                c.set_settings(std::move(changed));
            });
        add_perception_field(perception, "target_key", &settings::target_key);
        add_perception_field(perception, "last_seen_key", &settings::last_seen_key);
        add_perception_field(perception, "heard_key", &settings::heard_key);
        add_perception_field(perception, "heard_source_key", &settings::heard_source_key);
        registry.register_component<runtime::perceivable_component>("perceivable")
            .field("aim_height", &runtime::perceivable_component::aim_height);
    }
} // namespace

void runtime::register_perception_component_types(type_registry& registry)
{
    register_perception(registry);
}
