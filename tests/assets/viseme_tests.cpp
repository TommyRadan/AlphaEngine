// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/face_asset.hpp>
#include <assets/viseme_track.hpp>
#include <assets/visemes.hpp>
#include <core/math/constants.hpp>
#include <tests/support/test_support.hpp>

// Visemes and phonemes, English read as phonemes, speech found in audio,
// a line's words aligned to it, the track file, and the cook's tracks.
namespace
{
    using assets::phoneme;
    using assets::viseme;

    std::string spelled(const std::vector<phoneme>& phonemes)
    {
        std::string out;
        for (const phoneme p : phonemes)
        {
            out += out.empty() ? "" : " ";
            out += assets::phoneme_name(p);
        }
        return out;
    }

    constexpr std::uint32_t k_rate = 16000;

    // A pseudo-random value in [-1, 1], the same on every platform.
    struct noise
    {
        std::uint32_t state{12345u};

        float next()
        {
            state = state * 1664525u + 1013904223u;
            return static_cast<float>(state >> 8) / static_cast<float>(1u << 23) - 1.0f;
        }
    };

    // Three seconds of speech-like audio: a voiced harmonic tone from 0.3 to 0.8 s and from 1.1 to 1.5 s, a quiet
    // fricative's noise from 1.9 to 2.6 s, and a faint noise floor around them.
    std::vector<float> speech_like()
    {
        std::vector<float> samples(3 * k_rate);
        noise random;
        const auto inside = [](float t, float from, float to) { return t >= from && t < to; };
        for (std::size_t i = 0; i < samples.size(); ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(k_rate);
            float value = 0.002f * random.next();
            if (inside(t, 0.3f, 0.8f) || inside(t, 1.1f, 1.5f))
            {
                for (int k = 1; k <= 5; ++k)
                {
                    value += 0.3f / static_cast<float>(k) *
                             std::sin(core::math::two_pi * 150.0f * static_cast<float>(k) * t);
                }
            }
            else if (inside(t, 1.9f, 2.6f))
            {
                value += 0.0068f * random.next();
            }
            samples[i] = value;
        }
        return samples;
    }

#if ALPHA_WITH_AUDIO
    // A mono 16-bit WAV file of @p samples.
    std::string wav_of(const std::vector<float>& samples)
    {
        std::string out;
        const auto put = [&out](std::uint32_t value, int bytes)
        {
            for (int b = 0; b < bytes; ++b)
            {
                out.push_back(static_cast<char>((value >> (8 * b)) & 0xffu));
            }
        };
        const auto data = static_cast<std::uint32_t>(samples.size() * 2);
        out += "RIFF";
        put(36 + data, 4);
        out += "WAVEfmt ";
        put(16, 4);
        put(1, 2);
        put(1, 2);
        put(k_rate, 4);
        put(k_rate * 2, 4);
        put(2, 2);
        put(16, 2);
        out += "data";
        put(data, 4);
        for (const float sample : samples)
        {
            const auto value = static_cast<std::int16_t>(std::lround(std::clamp(sample, -1.0f, 1.0f) * 32767.0f));
            put(static_cast<std::uint16_t>(value), 2);
        }
        return out;
    }
#endif
} // namespace

TEST_CASE("visemes: every viseme and phoneme has its name and is found by it, and each phoneme shows a viseme")
{
    for (std::size_t v = 0; v < assets::viseme_count; ++v)
    {
        const auto value = static_cast<viseme>(v);
        CHECK(assets::find_viseme(assets::viseme_name(value)) == value);
    }
    for (std::size_t p = 0; p < assets::phoneme_count; ++p)
    {
        const auto value = static_cast<phoneme>(p);
        CHECK(assets::find_phoneme(assets::phoneme_name(value)) == value);
    }
    CHECK(assets::find_phoneme("ah0") == phoneme::ah);
    CHECK(assets::find_phoneme("QQ") == std::nullopt);
    CHECK(assets::find_viseme("aa") == viseme::aa);
    CHECK(assets::find_viseme("AA") == std::nullopt);

    CHECK(assets::phoneme_viseme(phoneme::m) == viseme::pp);
    CHECK(assets::phoneme_viseme(phoneme::v) == viseme::ff);
    CHECK(assets::phoneme_viseme(phoneme::dh) == viseme::th);
    CHECK(assets::phoneme_viseme(phoneme::ng) == viseme::kk);
    CHECK(assets::phoneme_viseme(phoneme::zh) == viseme::ch);
    CHECK(assets::phoneme_viseme(phoneme::er) == viseme::rr);
    CHECK(assets::phoneme_viseme(phoneme::ey) == viseme::e);
    CHECK(assets::phoneme_viseme(phoneme::y) == viseme::ih);
    CHECK(assets::phoneme_viseme(phoneme::ow) == viseme::oh);
    CHECK(assets::phoneme_viseme(phoneme::w) == viseme::ou);
    CHECK(assets::phoneme_viseme(phoneme::ae) == viseme::aa);

    // Silence is the rest pose; every other viseme opens or shapes the mouth.
    CHECK(assets::default_viseme_pose(viseme::sil).empty());
    for (std::size_t v = 1; v < assets::viseme_count; ++v)
    {
        CHECK_FALSE(assets::default_viseme_pose(static_cast<viseme>(v)).empty());
    }
}

TEST_CASE("visemes: the letter-to-sound rules read a list of English words as their phonemes")
{
    const std::vector<std::pair<std::string_view, std::string_view>> words{
        {"cat", "K AE T"},
        {"make", "M EY K"},
        {"time", "T AY M"},
        {"phone", "F OW N"},
        {"boat", "B OW T"},
        {"green", "G R IY N"},
        {"ship", "SH IH P"},
        {"think", "TH IH NG K"},
        {"night", "N AY T"},
        {"mouth", "M AW TH"},
        {"speech", "S P IY CH"},
        {"church", "CH ER CH"},
        {"quick", "K W IH K"},
        {"station", "S T EY SH AH N"},
        {"voice", "V OY S"},
        {"sing", "S IH NG"},
    };
    for (const auto& [word, expected] : words)
    {
        CAPTURE(word);
        CHECK(spelled(assets::word_phonemes(word)) == expected);
    }
}

TEST_CASE("visemes: the pronunciation list reads the words the rules would not, in any case")
{
    CHECK(spelled(assets::word_phonemes("The")) == "DH AH");
    CHECK(spelled(assets::word_phonemes("ONE")) == "W AH N");
    CHECK(spelled(assets::word_phonemes("you")) == "Y UW");
    CHECK(spelled(assets::word_phonemes("was")) == "W AA Z");
    CHECK(spelled(assets::word_phonemes("people")) == "P IY P AH L");
    CHECK(assets::word_phonemes("").empty());
    CHECK(assets::word_phonemes("'").empty());

    CHECK(assets::transcript_words("Hello, world! It's 3 o'clock - na\xc3\xafve") ==
          std::vector<std::string>{"Hello", "world", "It's", "o'clock", "na", "ve"});
}

TEST_CASE("visemes: speech is found in audio by its energy and a fricative's noise by its crossings")
{
    const std::vector<float> samples = speech_like();
    const std::vector<assets::speech_segment> segments = assets::find_speech_segments(samples, k_rate);
    REQUIRE(segments.size() == 3);
    const float expected[3][2] = {{0.3f, 0.8f}, {1.1f, 1.5f}, {1.9f, 2.6f}};
    for (std::size_t s = 0; s < 3; ++s)
    {
        CAPTURE(s);
        CHECK(std::abs(segments[s].start - expected[s][0]) <= 0.02f);
        CHECK(std::abs(segments[s].end - expected[s][1]) <= 0.02f);
    }

    // Silence, and one level throughout, are no speech and all speech.
    CHECK(assets::find_speech_segments(std::vector<float>(k_rate, 0.0f), k_rate).empty());
    std::vector<float> steady(k_rate);
    for (std::size_t i = 0; i < steady.size(); ++i)
    {
        steady[i] = 0.3f * std::sin(core::math::two_pi * 200.0f * static_cast<float>(i) / static_cast<float>(k_rate));
    }
    const std::vector<assets::speech_segment> whole = assets::find_speech_segments(steady, k_rate);
    REQUIRE(whole.size() == 1);
    CHECK(whole[0].start == 0.0f);
    CHECK(whole[0].end == doctest::Approx(1.0f));
}

TEST_CASE("visemes: a line's words are spread over its speech, each segment keyed from its first viseme to silence")
{
    // Stereo, each channel the same, so the mix to mono changes nothing.
    const std::vector<float> mono = speech_like();
    std::vector<float> stereo;
    for (const float sample : mono)
    {
        stereo.push_back(sample);
        stereo.push_back(sample);
    }
    const assets::viseme_track track = assets::make_viseme_track(stereo, 2, k_rate, "One, two... three!");
    CHECK(track.duration == doctest::Approx(3.0f));
    REQUIRE_FALSE(track.keys.empty());
    CHECK(track.keys.front() == assets::viseme_key{0.0f, viseme::sil});
    const auto at = [&track](float time) { return assets::viseme_at(track, time); };
    CHECK(at(0.2f) == viseme::sil);
    CHECK(at(0.32f) == viseme::ou); // "one": W
    CHECK(at(0.6f) == viseme::aa);  // its AH
    CHECK(at(0.9f) == viseme::sil);
    CHECK(at(1.12f) == viseme::dd); // "two": T
    CHECK(at(1.45f) == viseme::ou); // its UW
    CHECK(at(1.7f) == viseme::sil);
    CHECK(at(1.92f) == viseme::th); // "three": TH
    CHECK(at(2.55f) == viseme::ih); // its IY
    CHECK(at(2.8f) == viseme::sil);
    for (std::size_t k = 1; k < track.keys.size(); ++k)
    {
        CHECK(track.keys[k].time >= track.keys[k - 1].time);
        CHECK(track.keys[k].value != track.keys[k - 1].value);
    }

    // No words or no speech: silence throughout.
    const assets::viseme_track unspoken = assets::make_viseme_track(stereo, 2, k_rate, "...");
    REQUIRE(unspoken.keys.size() == 1);
    CHECK(unspoken.keys[0].value == viseme::sil);
}

TEST_CASE("visemes: a track file reads back as the track it was written from, the same bytes each time")
{
    assets::viseme_track track;
    track.duration = 1.52f;
    track.keys = {
        {0.0f, viseme::sil}, {0.21f, viseme::ou}, {0.27f, viseme::aa}, {0.4f, viseme::nn}, {0.52f, viseme::sil}};
    const std::string text = assets::write_viseme_track(track);
    CHECK(text == assets::write_viseme_track(track));
    CHECK(
        text ==
        R"({"format":"alphaengine.visemes","version":1,"duration_ms":1520,"keys":[[0,"sil"],[210,"ou"],[270,"aa"],[400,"nn"],[520,"sil"]]})"
        "\n");
    std::string error;
    const std::optional<assets::viseme_track> read = assets::parse_viseme_track(text, "a.visemes.json", error);
    REQUIRE_MESSAGE(read.has_value(), error);
    CHECK(*read == track);

    CHECK(assets::viseme_track_path("audio/en/hello.ogg") == "audio/en/hello.visemes.json");
    CHECK(assets::viseme_track_path("audio/v1.2/hello") == "audio/v1.2/hello.visemes.json");
    CHECK(assets::is_viseme_track_path("audio/en/HELLO.VISEMES.JSON"));
    CHECK_FALSE(assets::is_viseme_track_path("audio/en/hello.json"));

    const auto refused = [](std::string_view bad)
    {
        std::string reason;
        CHECK_FALSE(assets::parse_viseme_track(bad, "bad.visemes.json", reason).has_value());
        CHECK(reason.find("bad.visemes.json") != std::string::npos);
        return reason;
    };
    refused("[]");
    refused(R"({"format":"alphaengine.face","version":1})");
    refused(R"({"format":"alphaengine.visemes","version":2,"duration_ms":0,"keys":[[0,"sil"]]})");
    refused(R"({"format":"alphaengine.visemes","version":1,"duration_ms":-1,"keys":[[0,"sil"]]})");
    CHECK(refused(R"({"format":"alphaengine.visemes","version":1,"duration_ms":9,"keys":[[5,"sil"]]})")
              .find("in order") != std::string::npos);
    CHECK(refused(R"({"format":"alphaengine.visemes","version":1,"duration_ms":9,"keys":[[0,"sil"],[4,"xx"]]})")
              .find("'xx' is no viseme") != std::string::npos);
}

TEST_CASE("visemes: a face asset gives visemes its own poses, the rest taking the default ones")
{
    std::string error;
    const std::optional<assets::face_asset> face = assets::parse_face_asset(
        R"({ "format": "alphaengine.face", "version": 1, "visemes": { "aa": { "jawOpen": 0.9 } } })",
        "faces/a.face.json",
        error);
    REQUIRE_MESSAGE(face.has_value(), error);
    const assets::face_pose& open = face->viseme_pose(viseme::aa);
    REQUIRE(open.size() == 1);
    CHECK(open[0].first == assets::face_shape::jaw_open);
    CHECK(open[0].second == doctest::Approx(0.9f));
    CHECK(face->viseme_pose(viseme::pp) == assets::default_viseme_pose(viseme::pp));

    CHECK_FALSE(
        assets::parse_face_asset(
            R"({ "format": "alphaengine.face", "version": 1, "visemes": { "AA": { "jawOpen": 1 } } })", "f", error)
            .has_value());
    CHECK(error.find("'AA' is no viseme") != std::string::npos);
}

#if ALPHA_WITH_AUDIO
TEST_CASE("visemes: the cook gives each dialogue line's audio a track in every locale with its text, the same bytes")
{
    tests::temporary_directory source;
    source.write_file("dialogue/lines.dialogue.json", R"({
        "format": "alphaengine.dialogue", "version": 1, "audio": "audio/{locale}/{id}.wav",
        "lines": [ { "id": "count", "text_key": "line.count" },
                   { "id": "untold", "text_key": "line.untold" },
                   { "id": "quiet", "text_key": "line.count", "audio": null } ] })");
    source.write_file("strings/en.strings.json",
                      R"({ "format": "alphaengine.strings", "version": 1, "locale": "en",
                           "strings": { "line": { "count": "One, two, three." } } })");
    source.write_file("strings/de.strings.json",
                      R"({ "format": "alphaengine.strings", "version": 1, "locale": "de",
                           "strings": { "line": { "count": "Eins, zwei, drei." } } })");
    const std::string wav = wav_of(speech_like());
    source.write_file("audio/en/count.wav", wav);
    source.write_file("audio/en/untold.wav", wav);
    // The German line has a track of its own already, which ships as it is.
    source.write_file("audio/de/count.wav", wav);
    const std::string authored =
        R"({"format":"alphaengine.visemes","version":1,"duration_ms":3000,"keys":[[0,"sil"],[300,"aa"],[2600,"sil"]]})"
        "\n";
    source.write_file("audio/de/count.visemes.json", authored);

    const auto cook = [&source](const std::filesystem::path& output)
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        return assets::cook_content(source.path(), output);
    };
    tests::temporary_directory first;
    const assets::cook_report report = cook(first.path());
    CHECK(report.ok());
    CHECK(report.viseme_tracks == 1);
    const std::filesystem::path made = first.path() / "audio/en/count.visemes.json";
    REQUIRE(std::filesystem::exists(made));
    CHECK_FALSE(std::filesystem::exists(first.path() / "audio/en/untold.visemes.json"));
    CHECK(tests::read_file(first.path() / "audio/de/count.visemes.json") == authored);

    std::string error;
    const std::optional<assets::viseme_track> track =
        assets::parse_viseme_track(tests::read_file(made), "count.visemes.json", error);
    REQUIRE_MESSAGE(track.has_value(), error);
    CHECK(assets::viseme_at(*track, 0.32f) == viseme::ou);
    CHECK(assets::viseme_at(*track, 2.8f) == viseme::sil);

    // The manifest lists the track, and a second cook writes the same bytes.
    assets::asset_database cooked{first.path(), false};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    const assets::asset_record* listed = cooked.find("audio/en/count.visemes.json");
    REQUIRE(listed != nullptr);
    CHECK(listed->importer == "visemes");
    tests::temporary_directory second;
    CHECK(cook(second.path()).ok());
    CHECK(tests::read_file(second.path() / "audio/en/count.visemes.json") == tests::read_file(made));
}
#endif
