// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_audio.cpp
 * @brief Registers the audio components (with the engine's audio).
 *
 * - @c "audio_source": the clip, or the sound container, as a VFS path and how it plays;
 *   @c "audio_listener" has no settings.
 */

#include <runtime/components/component_types_areas.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/sound_container.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_convolution.hpp>
#include <core/audio/audio_graph_voice.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <runtime/components/audio_event_component.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_room_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/sound_player.hpp>

namespace
{
    using runtime::audio_source_component;
    using source_config = audio_source_component::config;

    // Rebuilds @p source with @p edit applied to its settings: for the
    // settings with no live setter, which only an unattached source takes.
    template<typename Edit>
    void rebuild_source(audio_source_component& source, Edit edit)
    {
        source_config settings = source.configuration();
        edit(settings);
        source = audio_source_component{std::move(settings)};
    }

    std::string clip_reference(const std::shared_ptr<core::audio_clip>& clip)
    {
        return clip != nullptr && !clip->key.empty() ? runtime::file_reference(clip->key) : std::string{};
    }

    std::optional<std::shared_ptr<core::audio_clip>> load_clip(const std::string& reference,
                                                               const runtime::engine_services* services)
    {
        if (reference.empty())
        {
            return std::shared_ptr<core::audio_clip>{};
        }
        if (services == nullptr || services->audio == nullptr)
        {
            LOG_WRN("runtime::audio_source_component: no audio mixer to load clip '%s' with", reference.c_str());
            return std::nullopt;
        }
        std::shared_ptr<core::audio_clip> clip = services->audio->load_clip(core::os::utf8_path(reference));
        if (clip == nullptr)
        {
            return std::nullopt;
        }
        return clip;
    }

    std::string response_reference(const std::shared_ptr<const core::audio_impulse_response>& response)
    {
        return response != nullptr && !response->key.empty() ? runtime::file_reference(response->key) : std::string{};
    }

    std::optional<std::shared_ptr<const core::audio_impulse_response>>
    load_response(const std::string& reference, const runtime::engine_services* services)
    {
        if (reference.empty())
        {
            return std::shared_ptr<const core::audio_impulse_response>{};
        }
        if (services == nullptr || services->audio == nullptr)
        {
            LOG_WRN("runtime::audio_reverb_zone_component: no audio mixer to load impulse response '%s' with",
                    reference.c_str());
            return std::nullopt;
        }
        std::shared_ptr<const core::audio_impulse_response> response =
            services->audio->load_impulse_response(core::os::utf8_path(reference));
        if (response == nullptr)
        {
            return std::nullopt;
        }
        return response;
    }

    std::string sound_reference(const std::shared_ptr<const assets::sound_container>& sound)
    {
        return sound != nullptr && !sound->key.empty() ? runtime::file_reference(sound->key) : std::string{};
    }

    std::optional<std::shared_ptr<const assets::sound_container>> load_sound(const std::string& reference,
                                                                             const runtime::engine_services* services)
    {
        if (reference.empty())
        {
            return std::shared_ptr<const assets::sound_container>{};
        }
        if (services == nullptr || services->sounds == nullptr)
        {
            LOG_WRN("runtime::audio_source_component: no sound player to load sound '%s' with", reference.c_str());
            return std::nullopt;
        }
        std::shared_ptr<const assets::sound_container> sound = services->sounds->load(reference);
        if (sound == nullptr)
        {
            return std::nullopt;
        }
        return sound;
    }

    std::string graph_reference(const std::shared_ptr<const core::audio_graph_program>& graph)
    {
        return graph != nullptr && !graph->key.empty() ? runtime::file_reference(graph->key) : std::string{};
    }

    std::optional<std::shared_ptr<const core::audio_graph_program>> load_graph(const std::string& reference,
                                                                               const runtime::engine_services* services)
    {
        if (reference.empty())
        {
            return std::shared_ptr<const core::audio_graph_program>{};
        }
        if (services == nullptr || services->sounds == nullptr)
        {
            LOG_WRN("runtime::audio_source_component: no sound player to load audio graph '%s' with",
                    reference.c_str());
            return std::nullopt;
        }
        std::shared_ptr<const core::audio_graph_program> graph = services->sounds->load_graph(reference);
        if (graph == nullptr)
        {
            return std::nullopt;
        }
        return graph;
    }

    bool is_spatial(const audio_source_component& source)
    {
        return source.is_spatial();
    }

    bool is_occluded(const audio_source_component& source)
    {
        return source.is_spatial() && source.configuration().occlusion;
    }

    // Sets @p source's occlusion fields to its settings with @p edit applied.
    template<typename Edit>
    void edit_occlusion(audio_source_component& source, Edit edit)
    {
        source_config settings = source.configuration();
        edit(settings);
        source.set_occlusion(settings.occlusion,
                             settings.occlusion_gain_db,
                             settings.occlusion_cutoff,
                             settings.occlusion_radius,
                             settings.occlusion_layers,
                             settings.occlusion_time);
    }

    // Sets @p source's cone to its settings with @p edit applied.
    template<typename Edit>
    void edit_cone(audio_source_component& source, Edit edit)
    {
        source_config settings = source.configuration();
        edit(settings);
        source.set_cone(
            settings.cone_inner_angle, settings.cone_outer_angle, settings.cone_outer_gain, settings.cone_outer_cutoff);
    }

    std::vector<core::math::vec3> curve_points_of(const audio_source_component& source)
    {
        std::vector<core::math::vec3> points;
        points.reserve(source.configuration().curve_points.size());
        for (const core::audio_curve_point& point : source.configuration().curve_points)
        {
            points.emplace_back(point.distance, point.gain, 0.0f);
        }
        return points;
    }

    void set_curve_points(audio_source_component& source, const std::vector<core::math::vec3>& points)
    {
        std::vector<core::audio_curve_point> curve;
        curve.reserve(points.size());
        for (const core::math::vec3& point : points)
        {
            curve.push_back({point.x, point.y});
        }
        source.set_distance_curve(source.configuration().curve, std::move(curve));
    }

    void register_audio(runtime::type_registry& registry)
    {
        registry.register_component<audio_source_component>("audio_source")
            .field("clip", &audio_source_component::clip, &audio_source_component::set_clip, clip_reference, load_clip)
            .asset("audio")
            .field("sound",
                   &audio_source_component::sound,
                   &audio_source_component::set_sound,
                   sound_reference,
                   load_sound)
            .asset("sound")
            .field("graph",
                   &audio_source_component::graph,
                   &audio_source_component::set_graph,
                   graph_reference,
                   load_graph)
            .asset("audio_graph")
            .field("gain", &audio_source_component::gain, &audio_source_component::set_gain)
            .field("pitch", &audio_source_component::pitch, &audio_source_component::set_pitch)
            .field("loop", &audio_source_component::loop, &audio_source_component::set_loop)
            .field(
                "bus",
                [](const audio_source_component& source) { return source.bus(); },
                [](audio_source_component& source, const std::string& value) { source.set_bus(value); })
            .field(
                "priority",
                [](const audio_source_component& source) { return static_cast<int>(source.priority()); },
                [](audio_source_component& source, int value)
                { source.set_priority(static_cast<std::uint8_t>(std::clamp(value, 0, 255))); })
            .field(
                "concurrency",
                [](const audio_source_component& source) { return source.concurrency(); },
                [](audio_source_component& source, const std::string& value) { source.set_concurrency(value); })
            .field(
                "play_on_attach",
                [](const audio_source_component& source) { return source.configuration().play_on_attach; },
                [](audio_source_component& source, bool value)
                { rebuild_source(source, [value](source_config& settings) { settings.play_on_attach = value; }); })
            .construct_only()
            .field("spatial",
                   is_spatial,
                   [](audio_source_component& source, bool value)
                   { rebuild_source(source, [value](source_config& settings) { settings.spatial = value; }); })
            .construct_only()
            .field("pan", &audio_source_component::pan, &audio_source_component::set_pan)
            .when([](const audio_source_component& source) { return !source.is_spatial(); })
            .field("lfe_send", &audio_source_component::lfe_send, &audio_source_component::set_lfe_send)
            .field(
                "min_distance",
                [](const audio_source_component& source) { return source.configuration().min_distance; },
                [](audio_source_component& source, float value)
                {
                    const source_config& settings = source.configuration();
                    source.set_attenuation(value, settings.max_distance, settings.rolloff);
                })
            .when(is_spatial)
            .field(
                "max_distance",
                [](const audio_source_component& source) { return source.configuration().max_distance; },
                [](audio_source_component& source, float value)
                {
                    const source_config& settings = source.configuration();
                    source.set_attenuation(settings.min_distance, value, settings.rolloff);
                })
            .when(is_spatial)
            .field(
                "rolloff",
                [](const audio_source_component& source) { return source.configuration().rolloff; },
                [](audio_source_component& source, float value)
                {
                    const source_config& settings = source.configuration();
                    source.set_attenuation(settings.min_distance, settings.max_distance, value);
                })
            .when(is_spatial)
            .field(
                "curve",
                [](const audio_source_component& source) { return source.configuration().curve; },
                [](audio_source_component& source, core::audio_distance_curve value)
                { source.set_distance_curve(value, source.configuration().curve_points); })
            .enumerators({{"linear", static_cast<int64_t>(core::audio_distance_curve::linear)},
                          {"inverse", static_cast<int64_t>(core::audio_distance_curve::inverse)},
                          {"exponential", static_cast<int64_t>(core::audio_distance_curve::exponential)},
                          {"custom", static_cast<int64_t>(core::audio_distance_curve::custom)}})
            .when(is_spatial)
            // Each point of a custom curve as a vec3: the distance in x, the gain in y, z unused.
            .field("curve_points", curve_points_of, set_curve_points)
            .when([](const audio_source_component& source)
                  { return source.is_spatial() && source.configuration().curve == core::audio_distance_curve::custom; })
            .field(
                "occlusion",
                [](const audio_source_component& source) { return source.configuration().occlusion; },
                [](audio_source_component& source, bool value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion = value; }); })
            .when(is_spatial)
            .field(
                "occlusion_gain_db",
                [](const audio_source_component& source) { return source.configuration().occlusion_gain_db; },
                [](audio_source_component& source, float value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion_gain_db = value; }); })
            .when(is_occluded)
            .field(
                "occlusion_cutoff",
                [](const audio_source_component& source) { return source.configuration().occlusion_cutoff; },
                [](audio_source_component& source, float value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion_cutoff = value; }); })
            .when(is_occluded)
            .field(
                "occlusion_radius",
                [](const audio_source_component& source) { return source.configuration().occlusion_radius; },
                [](audio_source_component& source, float value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion_radius = value; }); })
            .when(is_occluded)
            .field(
                "occlusion_layers",
                [](const audio_source_component& source)
                { return static_cast<int64_t>(source.configuration().occlusion_layers); },
                [](audio_source_component& source, int64_t value) {
                    edit_occlusion(
                        source, [value](source_config& c) { c.occlusion_layers = static_cast<std::uint32_t>(value); });
                })
            .when(is_occluded)
            .field(
                "occlusion_time",
                [](const audio_source_component& source) { return source.configuration().occlusion_time; },
                [](audio_source_component& source, float value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion_time = value; }); })
            .when(is_occluded)
            .field(
                "doppler",
                [](const audio_source_component& source) { return source.configuration().doppler; },
                [](audio_source_component& source, float value) { source.set_doppler(value); })
            .when(is_spatial)
            .field(
                "cone_inner_angle",
                [](const audio_source_component& source) { return source.configuration().cone_inner_angle; },
                [](audio_source_component& source, float value)
                { edit_cone(source, [value](source_config& c) { c.cone_inner_angle = value; }); })
            .when(is_spatial)
            .field(
                "cone_outer_angle",
                [](const audio_source_component& source) { return source.configuration().cone_outer_angle; },
                [](audio_source_component& source, float value)
                { edit_cone(source, [value](source_config& c) { c.cone_outer_angle = value; }); })
            .when(is_spatial)
            .field(
                "cone_outer_gain",
                [](const audio_source_component& source) { return source.configuration().cone_outer_gain; },
                [](audio_source_component& source, float value)
                { edit_cone(source, [value](source_config& c) { c.cone_outer_gain = value; }); })
            .when(is_spatial)
            .field(
                "cone_outer_cutoff",
                [](const audio_source_component& source) { return source.configuration().cone_outer_cutoff; },
                [](audio_source_component& source, float value)
                { edit_cone(source, [value](source_config& c) { c.cone_outer_cutoff = value; }); })
            .when(is_spatial)
            .field(
                "spread",
                [](const audio_source_component& source) { return source.configuration().spread; },
                [](audio_source_component& source, float value) { source.set_spread(value); })
            .when(is_spatial)
            .field(
                "air_absorption_cutoff",
                [](const audio_source_component& source) { return source.configuration().air_absorption_cutoff; },
                [](audio_source_component& source, float value)
                { source.set_air_absorption(value, source.configuration().air_absorption_distance); })
            .when(is_spatial)
            .field(
                "air_absorption_distance",
                [](const audio_source_component& source) { return source.configuration().air_absorption_distance; },
                [](audio_source_component& source, float value)
                { source.set_air_absorption(source.configuration().air_absorption_cutoff, value); })
            .when(is_spatial)
            .field(
                "wind_gain",
                [](const audio_source_component& source) { return source.configuration().wind_gain; },
                [](audio_source_component& source, float value) { source.set_wind_gain(value); })
            .field(
                "wind_parameter",
                [](const audio_source_component& source) { return source.configuration().wind_parameter; },
                [](audio_source_component& source, const std::string& value) { source.set_wind_parameter(value); })
            .placeholder_reason(
                [](const audio_source_component& source) -> std::string
                {
                    return source.clip() != nullptr && source.clip()->key.empty()
                               ? "its clip was not loaded from a file, so it has no path to reference"
                               : "";
                });

        registry.register_component<runtime::audio_listener_component>("audio_listener");

        using zone = runtime::audio_reverb_zone_component;
        using runtime::reverb_preset;
        using runtime::reverb_zone_shape;
        const auto is_custom = [](const zone& z) { return z.configuration().preset == reverb_preset::custom; };
        registry.register_component<zone>("audio_reverb_zone")
            .field(
                "shape",
                [](const zone& z) { return z.configuration().shape; },
                [](zone& z, reverb_zone_shape value) { z.configuration().shape = value; })
            .enumerators({{"box", static_cast<int64_t>(reverb_zone_shape::box)},
                          {"sphere", static_cast<int64_t>(reverb_zone_shape::sphere)}})
            .field(
                "half_extents",
                [](const zone& z) { return z.configuration().half_extents; },
                [](zone& z, const core::math::vec3& value) { z.configuration().half_extents = value; })
            .when([](const zone& z) { return z.configuration().shape == reverb_zone_shape::box; })
            .field(
                "radius",
                [](const zone& z) { return z.configuration().radius; },
                [](zone& z, float value) { z.configuration().radius = value; })
            .when([](const zone& z) { return z.configuration().shape == reverb_zone_shape::sphere; })
            .field(
                "blend_distance",
                [](const zone& z) { return z.configuration().blend_distance; },
                [](zone& z, float value) { z.configuration().blend_distance = value; })
            .field(
                "preset",
                [](const zone& z) { return z.configuration().preset; },
                [](zone& z, reverb_preset value) { z.configuration().preset = value; })
            .enumerators({{"room", static_cast<int64_t>(reverb_preset::room)},
                          {"hall", static_cast<int64_t>(reverb_preset::hall)},
                          {"cave", static_cast<int64_t>(reverb_preset::cave)},
                          {"arena", static_cast<int64_t>(reverb_preset::arena)},
                          {"bathroom", static_cast<int64_t>(reverb_preset::bathroom)},
                          {"custom", static_cast<int64_t>(reverb_preset::custom)}})
            .field(
                "room_size",
                [](const zone& z) { return z.configuration().custom.room_size; },
                [](zone& z, float value) { z.configuration().custom.room_size = value; })
            .when(is_custom)
            .field(
                "damping",
                [](const zone& z) { return z.configuration().custom.damping; },
                [](zone& z, float value) { z.configuration().custom.damping = value; })
            .when(is_custom)
            .field(
                "mix",
                [](const zone& z) { return z.configuration().custom.mix; },
                [](zone& z, float value) { z.configuration().custom.mix = value; })
            .when(is_custom)
            .field(
                "bus",
                [](const zone& z) { return z.configuration().bus; },
                [](zone& z, const std::string& value) { z.configuration().bus = value; })
            // A recorded room, in place of the preset: the bus's convolution reverb plays it.
            .field(
                "impulse_response",
                [](const zone& z) { return z.configuration().impulse_response; },
                [](zone& z, std::shared_ptr<const core::audio_impulse_response> value)
                { z.configuration().impulse_response = std::move(value); },
                response_reference,
                load_response)
            .asset("audio")
            .field(
                "pre_delay",
                [](const zone& z) { return z.configuration().pre_delay; },
                [](zone& z, float value) { z.configuration().pre_delay = value; })
            .when([](const zone& z) { return z.configuration().impulse_response != nullptr; })
            .field(
                "wet_gain",
                [](const zone& z) { return z.configuration().wet_gain; },
                [](zone& z, float value) { z.configuration().wet_gain = value; })
            .when([](const zone& z) { return z.configuration().impulse_response != nullptr; });

        using room = runtime::audio_room_component;
        const auto has_reverb = [](const room& r) { return r.configuration().reverb; };
        const auto room_custom = [](const room& r)
        { return r.configuration().reverb && r.configuration().preset == reverb_preset::custom; };
        registry.register_component<room>("audio_room")
            .field(
                "half_extents",
                [](const room& r) { return r.configuration().half_extents; },
                [](room& r, const core::math::vec3& value) { r.configuration().half_extents = value; })
            .field(
                "reverb",
                [](const room& r) { return r.configuration().reverb; },
                [](room& r, bool value) { r.configuration().reverb = value; })
            .field(
                "preset",
                [](const room& r) { return r.configuration().preset; },
                [](room& r, reverb_preset value) { r.configuration().preset = value; })
            .enumerators({{"room", static_cast<int64_t>(reverb_preset::room)},
                          {"hall", static_cast<int64_t>(reverb_preset::hall)},
                          {"cave", static_cast<int64_t>(reverb_preset::cave)},
                          {"arena", static_cast<int64_t>(reverb_preset::arena)},
                          {"bathroom", static_cast<int64_t>(reverb_preset::bathroom)},
                          {"custom", static_cast<int64_t>(reverb_preset::custom)}})
            .when(has_reverb)
            .field(
                "room_size",
                [](const room& r) { return r.configuration().custom.room_size; },
                [](room& r, float value) { r.configuration().custom.room_size = value; })
            .when(room_custom)
            .field(
                "damping",
                [](const room& r) { return r.configuration().custom.damping; },
                [](room& r, float value) { r.configuration().custom.damping = value; })
            .when(room_custom)
            .field(
                "mix",
                [](const room& r) { return r.configuration().custom.mix; },
                [](room& r, float value) { r.configuration().custom.mix = value; })
            .when(room_custom)
            .field(
                "blend_distance",
                [](const room& r) { return r.configuration().blend_distance; },
                [](room& r, float value) { r.configuration().blend_distance = value; })
            .when(has_reverb)
            .field(
                "bus",
                [](const room& r) { return r.configuration().bus; },
                [](room& r, const std::string& value) { r.configuration().bus = value; })
            .when(has_reverb);

        using portal = runtime::audio_portal_component;
        registry.register_component<portal>("audio_portal")
            .field(
                "width",
                [](const portal& p) { return p.configuration().width; },
                [](portal& p, float value) { p.configuration().width = value; })
            .field(
                "height",
                [](const portal& p) { return p.configuration().height; },
                [](portal& p, float value) { p.configuration().height = value; })
            .field("open", [](const portal& p) { return p.open(); }, [](portal& p, float value) { p.set_open(value); });

        using runtime::audio_event_component;
        registry.register_component<audio_event_component>("audio_event")
            .field(
                "event",
                [](const audio_event_component& e) { return e.event(); },
                [](audio_event_component& e, const std::string& value) { e.set_event(value); })
            .field("volume", &audio_event_component::volume, &audio_event_component::set_volume)
            .field(
                "spatial",
                [](const audio_event_component& e) { return e.is_spatial(); },
                [](audio_event_component& e, bool value)
                {
                    const audio_event_component::config& c = e.configuration();
                    e.set_flags(value, c.play_on_attach, c.allow_fadeout);
                })
            .field(
                "play_on_attach",
                [](const audio_event_component& e) { return e.configuration().play_on_attach; },
                [](audio_event_component& e, bool value)
                {
                    const audio_event_component::config& c = e.configuration();
                    e.set_flags(c.spatial, value, c.allow_fadeout);
                })
            .construct_only()
            .field(
                "allow_fadeout",
                [](const audio_event_component& e) { return e.configuration().allow_fadeout; },
                [](audio_event_component& e, bool value)
                {
                    const audio_event_component::config& c = e.configuration();
                    e.set_flags(c.spatial, c.play_on_attach, value);
                })
            // The parameter values as "name=value" pairs separated by commas ("RPM=1200, Surface=2").
            .field(
                "parameters",
                [](const audio_event_component& e)
                { return runtime::format_audio_event_parameters(e.configuration().parameters); },
                [](audio_event_component& e, const std::string& value)
                { e.set_parameters(runtime::parse_audio_event_parameters(value)); });
    }
} // namespace

void runtime::register_audio_component_types(type_registry& registry)
{
    register_audio(registry);
}
