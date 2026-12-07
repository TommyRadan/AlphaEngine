// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animation_compression.hpp
 * @brief How the cook compresses a model's animations, in the manner of the
 *        Animation Compression Library: curve fitting drops the keys the
 *        keys around them reproduce, quantisation stores what is left in 16
 *        bits per component of each channel's range, and both are held to an
 *        error bound measured on every joint in the model's space.
 *
 * **The error bound.** A compressed animation puts the origin of every node
 * it animates, every node under them, and the points @ref
 * animation_compression_settings::shell_distance from each of those origins
 * along its three axes (a shell of points around the joint, standing for the
 * skin it moves) within @ref animation_compression_settings::max_error
 * (0.1 mm by default) of where the source animation puts them in the
 * model's space, at every key time of the source and halfway between each
 * two (@ref animation_error). An error at a joint moves every joint under
 * it, so the bound holds for the whole hierarchy, not one channel at a
 * time.
 *
 * **Curve fitting.** Each translation, rotation and scale channel keeps the
 * fewest keys that a linear blend between them reproduces within a
 * tolerance (Ramer-Douglas-Peucker over the keys: a translation by its
 * distance, a rotation by its angle, a scale by its difference); a step
 * channel drops the keys that repeat the one before, and a cubic-spline
 * channel (or a linear one with easing) is first sampled into a linear one,
 * each segment split in halves until the halves follow it within the
 * tolerance. A channel keeps its first and last key, so the animation keeps
 * its length. The tolerances start from several times the bound shared out
 * over the hierarchy's depth (a rotation's divided by how far the joint
 * reaches to the shell points of the joints under it) and are halved until
 * the measured error is within the bound, the last try keeping every key.
 *
 * **Quantisation.** Each channel keeps its key times as they are and stores
 * each component of its values as a 16-bit fraction of the range that
 * component spans over the channel (its minimum and extent), a rotation's
 * four components in one hemisphere and renormalised when read; a channel
 * whose range is so wide that a 16-bit step would move a shell point by
 * more than a quarter of the bound keeps its values as floats, and should no
 * fit hold the bound so, that allowance narrows, down to every channel kept
 * as floats. Morph-target weight curves are kept as they are.
 *
 * An animation that cannot be held within the bound, even with every key
 * kept, or that compression would not make smaller (a cubic spline that
 * takes more linear keys than it has), is stored as it is. A cooked build
 * reads the compressed channels back into ordinary curves
 * (@ref decompress_animation), so playback costs what it did and holds
 * fewer keys.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <assets/gltf_importer.hpp>
#include <core/math/curve.hpp>
#include <core/math/math.hpp>

namespace assets
{
    /**
     * @brief How the cook compresses a model's animations (the meta's
     *        @c animation.compression, assets/model_animation.hpp).
     */
    struct animation_compression_settings
    {
        /** @brief Whether the model's animations are compressed (on unless the meta says @c false). */
        bool enabled{true};

        /** @brief The most a shell point may move from where the source puts it, in the model's units (metres). */
        float max_error{0.0001f};

        /** @brief How far from each joint its shell points stand, in the model's units (metres). */
        float shell_distance{0.03f};
    };

    /** @brief One channel of a compressed animation: its key times and its quantised values. */
    struct quantized_channel
    {
        // Step or linear: a cubic spline is fitted into a linear channel.
        core::math::interpolation mode{core::math::interpolation::linear};

        // Components per key: 3 for a translation or scale, 4 for a rotation
        // (w, x, y, z); 0 for a channel with no keys.
        uint8_t components{0};

        std::vector<float> times;

        // Whether the values are quantised; a channel whose range is too
        // wide for 16 bits to hold within the bound keeps them as floats.
        bool quantized{true};

        // Per component, the smallest value and the span up to the largest.
        std::array<float, 4> minimum{};
        std::array<float, 4> extent{};

        // Quantised: components values per key, each the fraction of its
        // component's extent above its minimum, in 65535ths.
        std::vector<uint16_t> values;

        // Not quantised: components values per key, as they are.
        std::vector<float> exact;
    };

    /** @brief One node's channels of a compressed animation. */
    struct compressed_track
    {
        std::size_t node{gltf_npos};
        quantized_channel translation;
        quantized_channel rotation;
        quantized_channel scale;
        // Kept as they are.
        std::vector<core::math::curve<float>> weights;
    };

    /** @brief An animation as @ref compress_animation leaves it, with what it measured. */
    struct compressed_animation
    {
        std::vector<compressed_track> tracks;

        // The largest distance a shell point moved from where the source
        // puts it (@ref animation_error), in the model's units.
        float error{0.0f};

        // The translation, rotation and scale keys of the source and those
        // kept, and the bytes they take in a cooked model as curves and
        // compressed.
        std::size_t source_keys{0};
        std::size_t kept_keys{0};
        std::size_t source_bytes{0};
        std::size_t kept_bytes{0};
    };

    /** @brief A quantised translation or scale channel as the curve it stands for. */
    core::math::curve<core::math::vec3> decode_vec3(const quantized_channel& channel);

    /** @brief A quantised rotation channel as the curve it stands for, each key renormalised. */
    core::math::curve<core::math::quat> decode_quat(const quantized_channel& channel);

    /** @brief @p compressed as the animation it stands for, named @p name and firing @p events. */
    gltf_animation decompress_animation(const compressed_animation& compressed,
                                        std::string name,
                                        std::vector<gltf_animation_event> events);

    /**
     * @brief The largest distance between where @p a and @p b put the shell
     *        points (each origin, and the points @p shell_distance along its
     *        axes) of every node of @p document either animates and every
     *        node under them, in the model's space, at every key time of
     *        @p a's translation, rotation and scale channels and halfway
     *        between each two. A node neither animates holds its own pose.
     */
    float animation_error(const gltf_document& document,
                          const gltf_animation& a,
                          const gltf_animation& b,
                          float shell_distance);

    /**
     * @brief @p animation of @p document fitted and quantised within
     *        @p settings' bound (see the file notes), or @c std::nullopt when
     *        compression is off, no fit holds the bound or the fit that does
     *        takes no less room than the curves.
     */
    std::optional<compressed_animation> compress_animation(const gltf_document& document,
                                                           const gltf_animation& animation,
                                                           const animation_compression_settings& settings);
} // namespace assets
