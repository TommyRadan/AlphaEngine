// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/audio_encode.hpp>
#include <assets/cook.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/ogg_audio.hpp>
#include <core/math/constants.hpp>
#include <core/memory_tracking.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // @p seconds of a @p frequency Hz sine at @p rate, at half full scale,
    // on @p channels channels, the second at half the first's amplitude.
    assets::pcm_audio sine(double frequency, std::uint32_t rate, std::uint32_t channels, double seconds)
    {
        assets::pcm_audio audio;
        audio.channels = channels;
        audio.sample_rate = rate;
        const auto frames = static_cast<std::size_t>(seconds * rate);
        audio.samples.resize(frames * channels);
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            const double phase =
                2.0 * static_cast<double>(core::math::pi) * frequency * static_cast<double>(frame) / rate;
            const auto value = static_cast<float>(0.5 * std::sin(phase));
            audio.samples[frame * channels] = value;
            if (channels == 2)
            {
                audio.samples[frame * channels + 1] = value * 0.5f;
            }
        }
        return audio;
    }

    // A 16-bit PCM WAV file of @p audio.
    std::vector<std::byte> wav_of(const assets::pcm_audio& audio)
    {
        std::vector<std::byte> out;
        const auto put = [&](std::uint32_t value, int bytes)
        {
            for (int i = 0; i < bytes; ++i)
            {
                out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xffu));
            }
        };
        const auto tag = [&](const char* text)
        {
            for (int i = 0; i < 4; ++i)
            {
                out.push_back(static_cast<std::byte>(text[i]));
            }
        };
        const auto data_bytes = static_cast<std::uint32_t>(audio.samples.size() * 2);
        tag("RIFF");
        put(36 + data_bytes, 4);
        tag("WAVE");
        tag("fmt ");
        put(16, 4);
        put(1, 2);
        put(audio.channels, 2);
        put(audio.sample_rate, 4);
        put(audio.sample_rate * audio.channels * 2, 4);
        put(audio.channels * 2, 2);
        put(16, 2);
        tag("data");
        put(data_bytes, 4);
        for (const float sample : audio.samples)
        {
            put(static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(sample * 32767.0f))), 2);
        }
        return out;
    }

    int rising_crossings(const assets::pcm_audio& audio, std::uint32_t channel)
    {
        int crossings = 0;
        for (std::size_t i = audio.channels + channel; i < audio.samples.size(); i += audio.channels)
        {
            if (audio.samples[i - audio.channels] < 0.0f && audio.samples[i] >= 0.0f)
            {
                ++crossings;
            }
        }
        return crossings;
    }

    float rms(const assets::pcm_audio& audio, std::uint32_t channel)
    {
        double sum = 0.0;
        std::size_t count = 0;
        for (std::size_t i = channel; i < audio.samples.size(); i += audio.channels)
        {
            sum += static_cast<double>(audio.samples[i]) * audio.samples[i];
            ++count;
        }
        return count == 0 ? 0.0f : static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
    }
} // namespace

TEST_CASE("audio encode: a WAV file decodes to its samples and channels")
{
    const assets::pcm_audio source = sine(440.0, 22050, 2, 0.25);
    std::string error;
    const std::optional<assets::pcm_audio> decoded = assets::decode_audio(wav_of(source), error);
    REQUIRE(decoded.has_value());
    CHECK(decoded->channels == 2);
    CHECK(decoded->sample_rate == 22050);
    REQUIRE(decoded->frames() == source.frames());
    CHECK(decoded->samples[101] == doctest::Approx(source.samples[101]).epsilon(0.001));

    const std::vector<std::byte> garbage(64, std::byte{3});
    CHECK_FALSE(assets::decode_audio(garbage, error).has_value());
    CHECK_FALSE(error.empty());
}

TEST_CASE("audio encode: resampling keeps the length in time and the tone")
{
    const assets::pcm_audio source = sine(1000.0, 44100, 1, 0.5);
    const assets::pcm_audio resampled = assets::resample_audio(source, 48000);
    CHECK(resampled.sample_rate == 48000);
    CHECK(resampled.frames() == 24000);
    CHECK(rising_crossings(resampled, 0) == doctest::Approx(rising_crossings(source, 0)).epsilon(0.01));
    CHECK(rms(resampled, 0) == doctest::Approx(rms(source, 0)).epsilon(0.02));
    CHECK(assets::resample_audio(source, 44100).samples == source.samples);
}

TEST_CASE("audio encode: a resampled constant keeps its level up to both ends, at any ratio")
{
    for (const std::uint32_t rate : {32000u, 44100u, 96000u})
    {
        CAPTURE(rate);
        assets::pcm_audio constant;
        constant.channels = 1;
        constant.sample_rate = rate;
        constant.samples.assign(rate / 10, 0.5f);
        const assets::pcm_audio resampled = assets::resample_audio(constant, 48000);
        REQUIRE(resampled.frames() == 4800);
        for (std::size_t frame = 0; frame < resampled.frames(); ++frame)
        {
            CAPTURE(frame);
            REQUIRE(resampled.samples[frame] == doctest::Approx(0.5f).epsilon(1e-4));
        }
    }
}

TEST_CASE("audio encode: a loop resampled as one has no step at its seam")
{
    // 441 whole cycles in a second at 44.1 kHz: a seamless loop.
    const assets::pcm_audio source = sine(441.0, 44100, 1, 1.0);
    const assets::pcm_audio resampled = assets::resample_audio(source, 48000, true);
    REQUIRE(resampled.frames() == 48000);
    // Every frame, the first and last included, is the sine at 48 kHz.
    for (const std::size_t frame :
         {std::size_t{0}, std::size_t{1}, std::size_t{24000}, std::size_t{47998}, std::size_t{47999}})
    {
        CAPTURE(frame);
        const double expected =
            0.5 * std::sin(2.0 * static_cast<double>(core::math::pi) * 441.0 * static_cast<double>(frame) / 48000.0);
        CHECK(resampled.samples[frame] == doctest::Approx(expected).epsilon(0.001).scale(1.0));
    }
    // The step across the seam is no larger than any step within the loop.
    float largest = 0.0f;
    for (std::size_t frame = 1; frame < resampled.frames(); ++frame)
    {
        largest = std::max(largest, std::abs(resampled.samples[frame] - resampled.samples[frame - 1]));
    }
    CHECK(std::abs(resampled.samples.front() - resampled.samples.back()) <= largest * 1.001f);
}

TEST_CASE("audio encode: Vorbis and Opus round-trip through core's decoder with their length and tone")
{
    const assets::pcm_audio source = sine(441.0, 44100, 2, 1.0);
    std::string error;

    const std::vector<std::byte> vorbis = assets::encode_ogg_vorbis(source, 0.4f, error);
    REQUIRE_FALSE(vorbis.empty());
    const std::optional<core::ogg_audio_info> vorbis_info =
        core::read_ogg_audio_info(vorbis.data(), vorbis.size(), vorbis.data(), vorbis.size());
    REQUIRE(vorbis_info.has_value());
    CHECK(vorbis_info->codec == core::ogg_codec::vorbis);
    CHECK(vorbis_info->sample_rate == 44100);
    CHECK(vorbis_info->channels == 2);
    CHECK(vorbis_info->frames == 44100);
    const std::optional<assets::pcm_audio> vorbis_decoded = assets::decode_audio(vorbis, error);
    REQUIRE(vorbis_decoded.has_value());
    CHECK(vorbis_decoded->frames() == 44100);
    CHECK(rising_crossings(*vorbis_decoded, 0) == doctest::Approx(441).epsilon(0.02));
    CHECK(rms(*vorbis_decoded, 1) / rms(*vorbis_decoded, 0) == doctest::Approx(0.5f).epsilon(0.05));

    const std::vector<std::byte> opus = assets::encode_ogg_opus(source, 96000, false, error);
    REQUIRE_FALSE(opus.empty());
    const std::optional<core::ogg_audio_info> opus_info =
        core::read_ogg_audio_info(opus.data(), opus.size(), opus.data(), opus.size());
    REQUIRE(opus_info.has_value());
    CHECK(opus_info->codec == core::ogg_codec::opus);
    CHECK(opus_info->sample_rate == 48000);
    CHECK(opus_info->frames == 48000);
    const std::optional<assets::pcm_audio> opus_decoded = assets::decode_audio(opus, error);
    REQUIRE(opus_decoded.has_value());
    CHECK(opus_decoded->frames() == 48000);
    CHECK(rising_crossings(*opus_decoded, 0) == doctest::Approx(441).epsilon(0.02));
    CHECK(rms(*opus_decoded, 1) / rms(*opus_decoded, 0) == doctest::Approx(0.5f).epsilon(0.05));
    // Ten times smaller than the 16-bit PCM it came from, at least.
    CHECK(opus.size() * 10 < source.samples.size() * 2);

    // The same samples encode to the same bytes.
    CHECK(assets::encode_ogg_opus(source, 96000, false, error) == opus);
    CHECK(assets::encode_ogg_vorbis(source, 0.4f, error) == vorbis);
}

TEST_CASE("audio encode: a soundtrack cooked to Opus in an archive streams from it in a bounded ring")
{
    REQUIRE(core::default_vfs().mount_count() == 0);
    tests::temporary_directory source;
    // Twelve seconds at 44.1 kHz stereo: over two megabytes of PCM.
    const assets::pcm_audio music = sine(220.0, 44100, 2, 12.0);
    const std::vector<std::byte> wav = wav_of(music);
    std::filesystem::create_directories(source.path() / "content" / "music");
    REQUIRE(core::os::write_file(source.path() / "content" / "music" / "theme.wav", wav.data(), wav.size()));
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Music"})");
    {
        // The meta asks for Opus.
        assets::asset_database database{source.path() / "content", true};
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        database.scan();
        std::string error;
        REQUIRE(database.set_import_settings(
            "music/theme.wav", nlohmann::json{{"format", "opus"}, {"bitrate", 64}}, error));
    }

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output.path(), &report, assets::cook_options{.archive = true}));
    }
    CHECK(report.ok());
    CHECK(report.audio == 1);
    CHECK(report.copied == 0);

    const std::filesystem::path archive = output.path() / "content.apak";
    assets::asset_database cooked{archive, false};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    const std::optional<std::string> cooked_music = cooked.cooked_path_of("music/theme.wav");
    REQUIRE(cooked_music.has_value());
    CHECK(cooked_music->ends_with(".opus"));
    const std::optional<std::uint64_t> cooked_size = core::archive_mount{archive}.file_size(*cooked_music);
    REQUIRE(cooked_size.has_value());
    CHECK(*cooked_size * 10 < wav.size());

    // The engine's wiring: the archive as the content root, and the mixer
    // reading the cooked file for the source's path.
    core::default_vfs().mount(std::make_unique<core::archive_mount>(archive));
    {
        core::async_io io{core::default_vfs()};
        core::audio mixer{nullptr, nullptr};
        mixer.set_io(&io);
        mixer.set_path_resolver(
            [&](const std::filesystem::path& path) -> std::filesystem::path
            {
                const std::optional<std::string> file = cooked.cooked_path_of(core::os::generic_path_to_utf8(path));
                return file.has_value() ? core::os::utf8_path(*file) : std::filesystem::path{};
            });
        mixer.init();
        const std::shared_ptr<core::audio_clip> clip = mixer.load_clip("music/theme.wav");
        REQUIRE(clip != nullptr);
        REQUIRE(clip->stream.has_value());
        CHECK(clip->stream->ogg.has_value());
        CHECK(clip->frame_count == 12 * 48000);

        const std::int64_t before = core::memory::stats(core::memory::tag::audio).bytes;
        core::audio_play_params params;
        params.clip = clip;
        params.loop = true;
        const core::audio_voice_id voice = mixer.play(params);
        // Over twenty seconds a quarter at a time, through the loop point:
        // the voice keeps playing from a two-second ring and never fails.
        for (int frame = 0; frame < 90; ++frame)
        {
            CHECK(core::memory::stats(core::memory::tag::audio).bytes - before == 48000 * 2 * 2 * 4);
            io.wait_idle();
            mixer.update(0.25);
            REQUIRE(mixer.is_playing(voice));
        }
        mixer.stop(voice);
        mixer.quit();
    }
    core::default_vfs().unmount_all();
}
