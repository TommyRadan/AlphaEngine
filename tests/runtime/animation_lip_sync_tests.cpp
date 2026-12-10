// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <assets/face_rig.hpp>
#include <assets/viseme_track.hpp>
#include <assets/visemes.hpp>
#include <core/math/constants.hpp>
#include <runtime/animation/face.hpp>
#include <runtime/animation/lip_sync.hpp>

// A face's lip sync: a track followed at a voice's place, and visemes
// estimated from a line's audio, eased and posed over the face rig.
namespace
{
    using assets::viseme;
    using runtime::animation::lip_sync;

    constexpr float k_step = 1.0f / 60.0f;

    float jaw(const lip_sync& lips)
    {
        runtime::animation::face_shape_weights shapes{};
        lips.pose(nullptr, 1.0f, shapes);
        return shapes[static_cast<std::size_t>(assets::face_shape::jaw_open)];
    }
} // namespace

TEST_CASE("lip sync: a track is followed at the voice's place, its visemes easing in and out")
{
    auto track = std::make_shared<assets::viseme_track>();
    track->duration = 1.0f;
    track->keys = {{0.0f, viseme::sil}, {0.2f, viseme::aa}, {0.6f, viseme::sil}};
    lip_sync lips;
    lips.play(track);
    CHECK(lips.playing());

    // The voice's place moves on; the mouth opens a little ahead of the sound and holds it.
    for (int step = 0; step < 27; ++step)
    {
        const float t = static_cast<float>(step) * k_step;
        lips.set_time(t);
        lips.advance(k_step);
        if (t < 0.1f)
        {
            CHECK(lips.weight(viseme::aa) == 0.0f);
        }
    }
    CHECK(lips.weight(viseme::aa) > 0.95f);
    CHECK(jaw(lips) == doctest::Approx(0.7f * lips.weight(viseme::aa)));

    // Past the sound, it eases closed without snapping shut.
    lips.set_time(0.6f);
    lips.advance(k_step);
    CHECK(lips.weight(viseme::aa) > 0.5f);
    for (int step = 0; step < 40; ++step)
    {
        lips.set_time(0.6f + static_cast<float>(step + 1) * k_step);
        lips.advance(k_step);
    }
    CHECK(lips.weight(viseme::aa) == 0.0f);
    CHECK(jaw(lips) == 0.0f);

    // Without a voice's place, it runs on its own clock; stopping eases it back to rest.
    lips.play(track);
    for (int step = 0; step < 24; ++step)
    {
        lips.advance(k_step);
    }
    CHECK(lips.time() == doctest::Approx(0.4f));
    CHECK(lips.weight(viseme::aa) > 0.9f);
    lips.stop();
    CHECK_FALSE(lips.playing());
    CHECK(lips.active());
    for (int step = 0; step < 60; ++step)
    {
        lips.advance(k_step);
    }
    CHECK_FALSE(lips.active());
}

TEST_CASE("lip sync: a line without a track opens the mouth on its voice and closes it in its silences")
{
    // One second of stereo at 48 kHz: a voiced tone from 0.2 to 0.6 s, silence around it.
    constexpr std::uint32_t rate = 48000;
    auto samples = std::make_shared<std::vector<float>>(static_cast<std::size_t>(rate) * 2);
    for (std::size_t i = 0; i < rate; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(rate);
        float value = 0.0f;
        if (t >= 0.2f && t < 0.6f)
        {
            for (int k = 1; k <= 4; ++k)
            {
                value +=
                    0.3f / static_cast<float>(k) * std::sin(core::math::two_pi * 140.0f * static_cast<float>(k) * t);
            }
        }
        (*samples)[i * 2 + 0] = value;
        (*samples)[i * 2 + 1] = value;
    }

    const assets::viseme_weights quiet = assets::estimate_visemes(*samples, 2, rate, 0.1f);
    for (const float weight : quiet)
    {
        CHECK(weight == 0.0f);
    }
    const assets::viseme_weights voiced = assets::estimate_visemes(*samples, 2, rate, 0.4f);
    CHECK(voiced[static_cast<std::size_t>(viseme::aa)] > 0.5f);

    lip_sync lips;
    lips.play_estimated(samples, *samples, 2, rate);
    float open_at_half = 0.0f;
    for (int step = 0; step < 57; ++step)
    {
        const float t = static_cast<float>(step) * k_step;
        lips.set_time(t);
        lips.advance(k_step);
        if (t < 0.18f)
        {
            CHECK(jaw(lips) == 0.0f);
        }
        if (step == 30)
        {
            open_at_half = jaw(lips);
        }
    }
    CHECK(open_at_half > 0.3f);
    CHECK(jaw(lips) < 0.02f);

    // A noise burst reads as a fricative.
    std::vector<float> hiss(static_cast<std::size_t>(rate) / 10 * 2);
    std::uint32_t state = 7u;
    for (float& sample : hiss)
    {
        state = state * 1664525u + 1013904223u;
        sample = 0.1f * (static_cast<float>(state >> 8) / static_cast<float>(1u << 23) - 1.0f);
    }
    const assets::viseme_weights fricative = assets::estimate_visemes(hiss, 2, rate, 0.05f);
    CHECK(fricative[static_cast<std::size_t>(viseme::ss)] > 0.5f);
    CHECK(fricative[static_cast<std::size_t>(viseme::aa)] == 0.0f);
}
