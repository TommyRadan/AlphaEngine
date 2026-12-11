// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_animation.cpp
 * @brief Registers the animation components: the sequence player and the
 *        animator.
 *
 * - @c "sequence_player": the sequence as an asset reference (a
 *   @c .sequence.json), whether it plays from its first frame, whether it
 *   loops and its speed; where it is in the sequence is not saved.
 * - @c "animator": the skeleton and clips (@c "rig") and the state machine
 *   and playback (@c "playback") as handle fields, which a clone copies;
 *   they come from an imported model and have no data form yet, so a
 *   populated animator is saved as a placeholder.
 */

#include <runtime/components/component_types_areas.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/log.hpp>
#include <runtime/components/animated_instances_component.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/sequence_player_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    // A sequence player's sequence field's value: the sequence and the
    // asset reference a scene file saves for it.
    struct sequence_asset
    {
        std::shared_ptr<const assets::sequence> sequence;
        std::string reference;
    };

    void register_sequence_player(runtime::type_registry& registry)
    {
        using component = runtime::sequence_player_component;
        registry.register_component<component>("sequence_player")
            .field(
                "sequence",
                [](const component& c) { return sequence_asset{c.sequence(), c.reference()}; },
                [](component& c, const sequence_asset& value) { c.set_sequence(value.sequence, value.reference); },
                [](const sequence_asset& value) { return value.sequence != nullptr ? value.reference : std::string{}; },
                [](const std::string& reference,
                   const runtime::engine_services* services) -> std::optional<sequence_asset>
                {
                    if (reference.empty())
                    {
                        return sequence_asset{};
                    }
                    std::string error;
                    std::shared_ptr<const assets::sequence> sequence = runtime::load_sequence(
                        reference, services != nullptr ? services->asset_database : nullptr, &error);
                    if (sequence == nullptr)
                    {
                        LOG_WRN("runtime::sequence_player_component: %s", error.c_str());
                        return std::nullopt;
                    }
                    return sequence_asset{std::move(sequence), reference};
                })
            .asset("sequence")
            .field("autoplay", &component::autoplay, &component::set_autoplay)
            .field("loop", &component::loop, &component::set_loop)
            .field("speed", &component::speed, &component::set_speed);
    }

    using runtime::animator_component;

    // What an animator plays: the skeleton and clips of an imported model.
    struct animator_rig
    {
        std::shared_ptr<const runtime::animation::skeleton> skeleton;
        std::vector<std::shared_ptr<const runtime::animation::animation_clip>> clips;
    };

    void register_animator(runtime::type_registry& registry)
    {
        registry.register_component<animator_component>("animator")
            .handle(
                "rig",
                [](const animator_component& c) { return animator_rig{c.skeleton(), c.clips()}; },
                [](animator_component& c, animator_rig rig)
                { c = animator_component{std::move(rig.skeleton), std::move(rig.clips)}; })
            .construct_only()
            .handle("playback", &animator_component::playback_snapshot, &animator_component::restore_playback)
            .placeholder_reason(
                [](const animator_component& c) -> std::string
                {
                    return c.skeleton() != nullptr || !c.clips().empty() ? "its skeleton, clips and bindings come from "
                                                                           "an imported model and have no data form yet"
                                                                         : "";
                });
    }
    void register_animated_instances(runtime::type_registry& registry)
    {
        using component = runtime::animated_instances_component;
        registry.register_component<component>("animated_instances")
            .field("model", &component::model)
            .asset("model")
            .field("animation", &component::animation)
            .asset("animation_texture")
            .field("mesh", &component::mesh)
            .field("near_count", &component::near_count)
            .field("near_distance", &component::near_distance)
            .field("release_distance", &component::release_distance)
            .field("casts_shadow", &component::casts_shadow);
    }
} // namespace

void runtime::register_sequence_component_types(type_registry& registry)
{
    register_sequence_player(registry);
}

void runtime::register_animation_component_types(type_registry& registry)
{
    register_animator(registry);
    register_animated_instances(registry);
}
