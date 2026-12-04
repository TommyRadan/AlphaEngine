// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_stream.hpp>
#include <core/audio/ogg_audio.hpp>
#include <core/memory_tracking.hpp>
#include <core/os/os.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // Half a second of a 441 Hz sine, mono at 44.1 kHz, as Ogg Vorbis.
    std::filesystem::path vorbis_fixture()
    {
        return std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests/fixtures/audio/sine_441hz_mono_44k.ogg";
    }

    // Half a second of a 480 Hz sine, stereo with the right channel at half
    // the left's amplitude, as Ogg Opus.
    std::filesystem::path opus_fixture()
    {
        return std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests/fixtures/audio/sine_480hz_stereo.opus";
    }

    std::vector<std::byte> read_bytes(const std::filesystem::path& path)
    {
        std::vector<std::byte> bytes;
        REQUIRE(core::os::read_file(path, bytes));
        return bytes;
    }

    // Every frame @p bytes decode to, fed @p piece bytes at a time.
    std::vector<float> decode_all(const std::vector<std::byte>& bytes, std::size_t piece)
    {
        core::ogg_audio_decoder decoder;
        std::vector<float> out;
        std::vector<float> block(512 * 2);
        std::size_t fed = 0;
        while (!decoder.finished() && !decoder.failed())
        {
            const std::size_t frames = decoder.decode(block.data(), 512);
            out.insert(out.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(frames * 2));
            if (frames == 0)
            {
                if (fed == bytes.size())
                {
                    break;
                }
                const std::size_t size = std::min(piece, bytes.size() - fed);
                decoder.feed(bytes.data() + fed, size);
                fed += size;
            }
        }
        CHECK_FALSE(decoder.failed());
        return out;
    }

    // The rising zero crossings of channel @p channel of stereo @p samples.
    int rising_crossings(const std::vector<float>& samples, std::size_t channel)
    {
        int crossings = 0;
        for (std::size_t i = 2 + channel; i < samples.size(); i += 2)
        {
            if (samples[i - 2] < 0.0f && samples[i] >= 0.0f)
            {
                ++crossings;
            }
        }
        return crossings;
    }

    float rms(const std::vector<float>& samples, std::size_t channel)
    {
        double sum = 0.0;
        std::size_t count = 0;
        for (std::size_t i = channel; i < samples.size(); i += 2)
        {
            sum += static_cast<double>(samples[i]) * samples[i];
            ++count;
        }
        return count == 0 ? 0.0f : static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
    }
} // namespace

TEST_CASE("ogg audio: the info names the codec, rate, channels and length from the first and last pages")
{
    const std::vector<std::byte> vorbis = read_bytes(vorbis_fixture());
    const std::optional<core::ogg_audio_info> vorbis_info =
        core::read_ogg_audio_info(vorbis.data(), vorbis.size(), vorbis.data(), vorbis.size());
    REQUIRE(vorbis_info.has_value());
    CHECK(vorbis_info->codec == core::ogg_codec::vorbis);
    CHECK(vorbis_info->sample_rate == 44100);
    CHECK(vorbis_info->channels == 1);
    CHECK(vorbis_info->frames == 22050);

    const std::vector<std::byte> opus = read_bytes(opus_fixture());
    const std::optional<core::ogg_audio_info> opus_info =
        core::read_ogg_audio_info(opus.data(), 4096, opus.data(), opus.size());
    REQUIRE(opus_info.has_value());
    CHECK(opus_info->codec == core::ogg_codec::opus);
    CHECK(opus_info->sample_rate == 48000);
    CHECK(opus_info->channels == 2);
    CHECK(opus_info->frames == 24000);

    CHECK(core::is_ogg(opus.data(), opus.size()));
    const std::vector<std::byte> garbage(64, std::byte{7});
    CHECK_FALSE(core::is_ogg(garbage.data(), garbage.size()));
    std::string error;
    CHECK_FALSE(core::read_ogg_audio_info(garbage.data(), garbage.size(), garbage.data(), garbage.size(), &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("ogg audio: a Vorbis file decodes to its length and its tone, a mono channel on both sides")
{
    const std::vector<float> samples = decode_all(read_bytes(vorbis_fixture()), 1 << 20);
    CHECK(samples.size() == 22050 * 2);
    // 441 Hz for half a second: about 220 cycles.
    CHECK(rising_crossings(samples, 0) >= 215);
    CHECK(rising_crossings(samples, 0) <= 225);
    // ffmpeg's sine source is an eighth of full scale: an RMS of about 0.088.
    CHECK(rms(samples, 0) == doctest::Approx(0.0884f).epsilon(0.05));
    CHECK(rms(samples, 0) == doctest::Approx(rms(samples, 1)));
}

TEST_CASE("ogg audio: an Opus file decodes to its length after the pre-skip, each channel its own")
{
    const std::vector<float> samples = decode_all(read_bytes(opus_fixture()), 1 << 20);
    CHECK(samples.size() == 24000 * 2);
    CHECK(rising_crossings(samples, 0) >= 235);
    CHECK(rising_crossings(samples, 0) <= 245);
    CHECK(rms(samples, 1) / rms(samples, 0) == doctest::Approx(0.5f).epsilon(0.05));
}

TEST_CASE("ogg audio: bytes fed a few at a time decode to the same frames as the whole file")
{
    for (const std::filesystem::path& path : {vorbis_fixture(), opus_fixture()})
    {
        const std::vector<std::byte> bytes = read_bytes(path);
        CHECK(decode_all(bytes, 7) == decode_all(bytes, bytes.size()));
    }
}

TEST_CASE("ogg audio: a short clip loads whole at its own rate, with no platform decoder")
{
    core::audio mixer{nullptr, nullptr};
    mixer.set_stream_threshold(10.0);
    const std::shared_ptr<core::audio_clip> clip = mixer.load_clip(vorbis_fixture());
    REQUIRE(clip != nullptr);
    CHECK_FALSE(clip->stream.has_value());
    CHECK(clip->frame_count == 22050);
    CHECK(clip->sample_rate == 44100);
    CHECK(clip->samples.size() == 22050 * 2);
}

TEST_CASE("ogg audio: a resolved path reads another file, and the clip keeps the path it was asked for")
{
    core::audio mixer{nullptr, nullptr};
    mixer.set_path_resolver([](const std::filesystem::path&) { return opus_fixture(); });
    const std::filesystem::path asked = "music/theme.wav";
    const std::shared_ptr<core::audio_clip> clip = mixer.load_clip(asked);
    REQUIRE(clip != nullptr);
    CHECK(clip->sample_rate == 48000);
    CHECK(clip->key == core::default_vfs().canonical_key(asked));
}

TEST_CASE("ogg audio stream: a looping stream decodes into its ring and plays the file again from its start")
{
    for (const std::filesystem::path& path : {vorbis_fixture(), opus_fixture()})
    {
        const std::vector<std::byte> bytes = read_bytes(path);
        const std::vector<float> whole = decode_all(bytes, bytes.size());
        const core::ogg_audio_info info =
            *core::read_ogg_audio_info(bytes.data(), bytes.size(), bytes.data(), bytes.size());

        core::audio_stream stream{path, info, bytes.size(), true, core::audio_stream::chunk_frames * 2};
        CHECK(stream.sample_rate() == info.sample_rate);
        CHECK(stream.file_frames() == info.frames);
        stream.prime();
        CHECK(stream.published() == core::audio_stream::chunk_frames);
        stream.pump(nullptr);
        CHECK(stream.published() == stream.capacity());

        float left = 0.0f;
        float right = 0.0f;
        REQUIRE(stream.read(100, left, right));
        CHECK(left == whole[200]);
        CHECK(right == whole[201]);
        CHECK_FALSE(stream.read(stream.capacity(), left, right));

        // Played on, the ring takes the rest of the file and then the file
        // again from its first frame: the loop point is sample-exact.
        const std::uint64_t file_frames = info.frames;
        std::uint64_t played = 0;
        while (stream.published() < file_frames + 1000)
        {
            played = stream.published() - core::audio_stream::chunk_frames;
            stream.release(played);
            stream.pump(nullptr);
            REQUIRE(stream.published() > played + core::audio_stream::chunk_frames);
        }
        for (std::uint64_t frame = file_frames - 10; frame < file_frames + 1000; frame += 97)
        {
            REQUIRE(stream.read(frame, left, right));
            const std::uint64_t at = (frame % file_frames) * 2;
            CHECK(left == whole[at]);
            CHECK(right == whole[at + 1]);
        }
        CHECK_FALSE(stream.failed());
    }
}

TEST_CASE("ogg audio stream: a long clip streams through the I/O thread in a bounded ring and plays to its end")
{
    core::async_io io{core::default_vfs()};
    core::audio mixer{nullptr, nullptr};
    mixer.set_io(&io);
    // Half a second is long enough to stream.
    mixer.set_stream_threshold(0.25);
    mixer.init();
    const std::shared_ptr<core::audio_clip> clip = mixer.load_clip(opus_fixture());
    REQUIRE(clip != nullptr);
    REQUIRE(clip->stream.has_value());
    REQUIRE(clip->stream->ogg.has_value());
    CHECK(clip->samples.empty());
    CHECK(clip->frame_count == 24000);
    CHECK(clip->sample_rate == 48000);

    const std::int64_t before = core::memory::stats(core::memory::tag::audio).bytes;
    core::audio_play_params params;
    params.clip = clip;
    const core::audio_voice_id voice = mixer.play(params);
    CHECK(mixer.is_playing(voice));
    // The voice holds a two-second ring at the file's rate however long the
    // file is, not the decoded clip.
    CHECK(core::memory::stats(core::memory::tag::audio).bytes - before == 48000 * 2 * 2 * 4);

    int frames = 0;
    while (mixer.is_playing(voice) && frames < 100)
    {
        CHECK(core::memory::stats(core::memory::tag::audio).bytes - before == 48000 * 2 * 2 * 4);
        io.wait_idle();
        mixer.update(0.1);
        ++frames;
    }
    CHECK_FALSE(mixer.is_playing(voice));
    CHECK(frames >= 5);
    CHECK(frames <= 7);
    CHECK(core::memory::stats(core::memory::tag::audio).bytes == before);
    mixer.quit();
}
