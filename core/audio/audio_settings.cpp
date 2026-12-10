// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <core/audio/audio_settings.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

#include <core/audio/audio.hpp>
#include <core/log.hpp>
#include <core/settings_registry.hpp>

namespace core
{
    namespace
    {
        // Each built-in bus's field: its bus, its key and its member.
        struct bus_field
        {
            audio_bus_id bus;
            const char* name;
            float audio_settings::*member;
        };

        constexpr std::array<bus_field, 5> k_fields = {{
            {audio_buses::master, "master", &audio_settings::master_volume},
            {audio_buses::music, "music", &audio_settings::music_volume},
            {audio_buses::effects, "effects", &audio_settings::effects_volume},
            {audio_buses::voice, "voice", &audio_settings::voice_volume},
            {audio_buses::ui, "ui", &audio_settings::ui_volume},
        }};

        constexpr float k_max_volume = 4.0f;
    } // namespace

    void register_settings(settings_registry& registry, audio_settings& out)
    {
        typed_section<audio_settings> section = add_typed_section(registry, "audio", out);
        for (const bus_field& field : k_fields)
        {
            const std::string name = field.name;
            std::string upper = name;
            for (char& c : upper)
            {
                c = static_cast<char>(c - 'a' + 'A');
            }
            std::string flag = "--audio-" + name + "-volume";
            std::string help = "  " + flag + " <gain>";
            help.resize(std::max<std::size_t>(help.size() + 2, 27), ' ');
            help += "volume of the " + name + " bus, 0 to 4 (default 1)\n";
            section.add_number(name + "_volume", field.member, 0.0f, k_max_volume)
                .with_env("ALPHAENGINE_AUDIO_" + upper + "_VOLUME")
                .with_cli(std::move(flag))
                .with_help(std::move(help));
        }
        section
            .add_choice(
                "spatialization",
                [](std::string_view s) { return audio_spatialization_from_string(s).has_value(); },
                [](audio_settings& s, std::string_view text)
                { s.spatialization = *audio_spatialization_from_string(text); },
                [](const audio_settings& s) -> std::string { return std::string{to_string(s.spatialization)}; },
                "panning or hrtf")
            .with_env("ALPHAENGINE_AUDIO_SPATIALIZATION")
            .with_cli("--audio-spatialization")
            .with_help("  --audio-spatialization <m>\n"
                       "                           spatial sound: panning (stereo, the default), or hrtf\n"
                       "                           (binaural, through a model of the head, for headphones)\n");
        section.add_count("max_voices", &audio_settings::max_voices, 1, static_cast<unsigned int>(audio::k_max_voices))
            .with_env("ALPHAENGINE_AUDIO_MAX_VOICES")
            .with_cli("--audio-max-voices")
            .with_help("  --audio-max-voices <n>   the most voices mixed at once, 1 to 64 (default 32);\n"
                       "                           the rest play on virtually, silent\n");
        section.add_number("speed_of_sound", &audio_settings::speed_of_sound, 1.0f, 100000.0f)
            .with_env("ALPHAENGINE_AUDIO_SPEED_OF_SOUND")
            .with_cli("--audio-speed-of-sound")
            .with_help("  --audio-speed-of-sound <m/s>\n"
                       "                           the speed of sound Doppler shifts by (default 343)\n");
        section.add_number("doppler_scale", &audio_settings::doppler_scale, 0.0f, 10.0f)
            .with_env("ALPHAENGINE_AUDIO_DOPPLER_SCALE")
            .with_cli("--audio-doppler-scale")
            .with_help("  --audio-doppler-scale <s>\n"
                       "                           how strongly velocities shift pitch, 0 for no Doppler\n"
                       "                           (default 1)\n");
        section
            .add_choice(
                "speakers",
                [](std::string_view s) { return audio_speakers_from_string(s).has_value(); },
                [](audio_settings& s, std::string_view text) { s.speakers = *audio_speakers_from_string(text); },
                [](const audio_settings& s) -> std::string { return std::string{to_string(s.speakers)}; },
                "stereo, headphones, quad, 5.1 or 7.1")
            .with_env("ALPHAENGINE_AUDIO_SPEAKERS")
            .with_cli("--audio-speakers")
            .with_help("  --audio-speakers <l>     the speakers: stereo (the default), headphones (through a\n"
                       "                           model of the head), quad, 5.1 or 7.1\n");
        section.set_log_resolved(
            [](const audio_settings& settings)
            {
                LOG_INF("Audio: bus volumes master %.2f, music %.2f, effects %.2f, voice %.2f, ui %.2f; "
                        "spatialization %s; speakers %s; %u voices; Doppler at %.0f m/s, scale %.2f",
                        settings.master_volume,
                        settings.music_volume,
                        settings.effects_volume,
                        settings.voice_volume,
                        settings.ui_volume,
                        std::string{to_string(settings.spatialization)}.c_str(),
                        std::string{to_string(settings.speakers)}.c_str(),
                        settings.max_voices,
                        settings.speed_of_sound,
                        settings.doppler_scale);
            });
    }

    void apply_settings(audio& mixer, const audio_settings& settings)
    {
        for (const bus_field& field : k_fields)
        {
            mixer.set_bus_volume(field.bus, settings.*field.member);
        }
        mixer.set_speakers(settings.speakers);
        mixer.set_spatialization(settings.spatialization);
        mixer.set_max_voices(settings.max_voices);
        mixer.set_doppler(audio_doppler{settings.speed_of_sound, settings.doppler_scale});
    }

    audio_settings capture_settings(const audio& mixer)
    {
        audio_settings settings;
        for (const bus_field& field : k_fields)
        {
            settings.*field.member = std::min(mixer.bus_volume(field.bus), k_max_volume);
        }
        settings.spatialization = mixer.spatialization();
        settings.speakers = mixer.speakers();
        settings.max_voices = static_cast<unsigned int>(mixer.max_voices());
        settings.speed_of_sound = mixer.doppler().speed_of_sound;
        settings.doppler_scale = mixer.doppler().scale;
        return settings;
    }

    nlohmann::json to_json(const audio_settings& settings)
    {
        nlohmann::json values = nlohmann::json::object();
        for (const bus_field& field : k_fields)
        {
            values[std::string{field.name} + "_volume"] = settings.*field.member;
        }
        values["spatialization"] = std::string{to_string(settings.spatialization)};
        values["speakers"] = std::string{to_string(settings.speakers)};
        values["max_voices"] = settings.max_voices;
        values["speed_of_sound"] = settings.speed_of_sound;
        values["doppler_scale"] = settings.doppler_scale;
        return values;
    }
} // namespace core
