// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file motion_database.hpp
 * @brief Motion databases: the frames of a model's animations described by
 *        features a character matches what it is doing and is asked to do
 *        against, and the search for the nearest one, as motion matching
 *        plays them.
 *
 * A database's source is a @c .motiondb.json file:
 * @code{.json}
 * {
 *   "model": "models/robot/robot.gltf",
 *   "sample_rate": 30,
 *   "root": "hips",
 *   "up": [0, 1, 0], "forward": [0, 0, 1],
 *   "mirror": true,
 *   "clips": [ { "animation": "locomotion", "start": 0, "end": 40, "loop": false, "tags": ["walk"] } ],
 *   "features": [
 *     { "type": "joint_position", "joint": "left_foot", "weight": 1 },
 *     { "type": "joint_velocity", "joint": "hips", "weight": 1 },
 *     { "type": "trajectory_position", "time": 0.5, "weight": 1 },
 *     { "type": "trajectory_facing", "time": 0.5, "weight": 1 }
 *   ]
 * }
 * @endcode
 * The @c "model" is the glTF model whose animations it takes, by its path
 * under the content root or its GUID; each clip names one of its
 * animations, the seconds of it the database takes (by default all of
 * it), whether it loops and its tags (at most 32 across the database). A
 * joint is named as a humanoid bone (assets/humanoid_rig.hpp) the model's
 * meta maps, or else as a node. The @c "root" (by default the hips) is the
 * joint whose place on the ground, and whose facing across it (the
 * model's @c "forward", by default glTF's +Z, as the joint carries it),
 * is the character's: the frame the features are measured in, and whose
 * motion over the clip is the trajectory. A @c "mirror" database also
 * holds every frame mirrored across the character's sagittal plane, its
 * joints' features taken from their counterparts on the other side (the
 * features then name joints as humanoid bones).
 *
 * The features, each with a @c "weight" (1 by default):
 * - @c "joint_position": where the joint is, relative to the character's
 *   place on the ground, in the character's frame: three numbers (across,
 *   up and forward);
 * - @c "joint_velocity": how fast it moves, in metres per second, in the
 *   same frame;
 * - @c "trajectory_position": where the character will be @c "time"
 *   seconds on, across the ground in its frame: two numbers;
 * - @c "trajectory_facing": which way it will face then, as a direction
 *   across the ground in its frame: two numbers.
 *
 * @ref build_motion_database samples every clip at the sample rate (a
 * frame whose trajectory runs past the end of a clip that does not loop is
 * left out: nothing can be asked of it; a looping clip carries its root's
 * motion on into its next pass), normalises each feature by its spread
 * over the database (the mean of its dimensions' variances, so a feature's
 * direction is kept) and scales it by its weight. The frames are kept in
 * runs of @ref motion_database::run_length within a clip, each with its
 * box in feature space, which @ref search_motion_database skips when it
 * cannot hold a frame better than the best found. The same source and
 * model build the same table, which @ref write_motion_database writes the
 * same bytes of on every run; the cook writes it for each @c .motiondb.json
 * (@c cooked/<guid>.amdb, assets/cook.hpp).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    struct gltf_document;

    /** @brief What a motion feature measures (see the file comment). */
    enum class motion_feature_kind : std::uint8_t
    {
        joint_position,
        joint_velocity,
        trajectory_position,
        trajectory_facing,
    };

    /** @brief One feature of a motion database's schema. */
    struct motion_feature
    {
        motion_feature_kind kind{motion_feature_kind::joint_position};
        // joint_position, joint_velocity: the joint, as a humanoid bone or a node's name.
        std::string joint;
        // trajectory_position, trajectory_facing: seconds ahead.
        float time{0.0f};
        float weight{1.0f};

        bool operator==(const motion_feature&) const = default;
    };

    /** @brief How many numbers a feature of @p kind takes in a frame: three for a joint's, two for a trajectory's. */
    ALPHA_API std::size_t motion_feature_dimensions(motion_feature_kind kind) noexcept;

    /** @brief The name a source gives @p kind (@c "joint_position", ...). */
    ALPHA_API std::string_view motion_feature_name(motion_feature_kind kind) noexcept;

    /** @brief One clip of a motion database: a range of one of the model's animations. */
    struct motion_clip_range
    {
        std::string animation;
        float start{0.0f};
        // None: the animation's end.
        std::optional<float> end;
        bool loop{false};
        std::vector<std::string> tags;

        bool operator==(const motion_clip_range&) const = default;
    };

    /** @brief A @c .motiondb.json file (see the file comment). */
    struct motion_database_source
    {
        std::string model;
        float sample_rate{30.0f};
        std::string root{"hips"};
        core::math::vec3 up{0.0f, 1.0f, 0.0f};
        core::math::vec3 forward{0.0f, 0.0f, 1.0f};
        bool mirror{false};
        std::vector<motion_clip_range> clips;
        std::vector<motion_feature> features;

        bool operator==(const motion_database_source&) const = default;
    };

    /**
     * @brief The source @p text describes, or @c std::nullopt with the
     *        reason in @p error: not an object, no model, no clip or no
     *        feature, an unknown feature type, a joint feature with no
     *        joint, a trajectory feature at a time not above 0, a range that
     *        ends before it starts, a sample rate not above 0, more than 32
     *        tags. An unknown key is a warning naming @p label.
     */
    ALPHA_API std::optional<motion_database_source>
    parse_motion_database_source(std::string_view text, std::string_view label = {}, std::string* error = nullptr);

    /** @brief One clip of a built database: its range and where its frames are. */
    struct motion_database_clip
    {
        std::string animation;
        float start{0.0f};
        float end{0.0f};
        bool loop{false};
        // Bit i set: the clip carries the database's tag i.
        std::uint32_t tags{0};
        bool mirrored{false};
        std::uint32_t first_frame{0};
        std::uint32_t frame_count{0};

        bool operator==(const motion_database_clip&) const = default;
    };

    /**
     * @brief A built motion database (see the file comment): its schema, its
     *        clips, and every frame's normalised, weighted features, with the
     *        runs' boxes.
     */
    struct motion_database
    {
        /** @brief Frames per run, the unit the search skips by. */
        static constexpr std::uint32_t run_length = 16;
        /** @brief "No frame". */
        static constexpr std::size_t npos = static_cast<std::size_t>(-1);

        std::vector<motion_feature> features;
        float sample_rate{30.0f};
        // The source's root joint and model-space axes: the character's
        // frame is the root's place on the ground and its facing across it.
        std::string root{"hips"};
        core::math::vec3 up{0.0f, 1.0f, 0.0f};
        core::math::vec3 forward{0.0f, 0.0f, 1.0f};
        std::vector<std::string> tags;
        // The numbers a frame holds, the sum of its features' dimensions.
        std::size_t dimensions{0};
        // Per dimension: normalised = (raw - offset) * scale.
        std::vector<float> offsets;
        std::vector<float> scales;

        std::vector<motion_database_clip> clips;
        // Per frame: its clip and its time in the animation, in seconds.
        std::vector<std::uint32_t> frame_clips;
        std::vector<float> frame_times;
        // Frame after frame, @ref dimensions normalised numbers each.
        std::vector<float> values;

        // Per run: its first frame and frame count (a clip's frames, cut
        // into runs of run_length), and its box, @ref dimensions numbers
        // each.
        std::vector<std::uint32_t> run_starts;
        std::vector<std::uint32_t> run_counts;
        std::vector<float> run_min;
        std::vector<float> run_max;

        std::size_t frame_count() const noexcept
        {
            return frame_times.size();
        }

        /** @brief The tag named @p name's bit, or 0 for a tag the database lacks. */
        std::uint32_t tag_mask(std::string_view name) const noexcept;

        bool operator==(const motion_database&) const = default;
    };

    /**
     * @brief Builds the database @p source describes from @p model, the
     *        imported model it names, with its humanoid rig applied; or
     *        @c std::nullopt with the reason in @p error: a clip names an
     *        animation the model lacks or a range outside it, a joint names
     *        neither a mapped bone nor a node, a mirrored joint has no
     *        counterpart, or no frame is left.
     */
    ALPHA_API std::optional<motion_database> build_motion_database(const motion_database_source& source,
                                                                   const gltf_document& model,
                                                                   std::string* error = nullptr);

    /**
     * @brief The frame of clip @p clip nearest @p time (seconds of its
     *        animation), clamped to the clip's frames; @ref motion_database::npos
     *        for an unknown clip or one without frames.
     */
    ALPHA_API std::size_t motion_database_frame(const motion_database& database, std::size_t clip, float time) noexcept;

    /** @brief The binary form of @p database (little-endian, the same bytes for the same database). */
    ALPHA_API std::vector<std::byte> write_motion_database(const motion_database& database);

    /** @brief The database @p bytes holds, or @c std::nullopt with the reason in @p error. */
    ALPHA_API std::optional<motion_database> read_motion_database(std::span<const std::byte> bytes,
                                                                  std::string* error = nullptr);

    /**
     * @brief @p raw (a frame's features as measured, @ref
     *        motion_database::dimensions numbers in the schema's order)
     *        normalised and weighted as the database's frames are, into
     *        @p out.
     */
    ALPHA_API void
    normalize_motion_query(const motion_database& database, std::span<const float> raw, std::vector<float>& out);

    /** @brief Frame @p frame's features as measured: the inverse of @ref normalize_motion_query. */
    ALPHA_API void motion_frame_features(const motion_database& database, std::size_t frame, std::vector<float>& out);

    /** @brief What a search asks for. */
    struct motion_search
    {
        // A normalised query (normalize_motion_query), dimensions numbers.
        std::span<const float> query;
        // The frame that carries on what plays (the next frame of the
        // current clip), which costs @ref switch_cost less than any other;
        // npos for none.
        std::size_t continuing{motion_database::npos};
        float switch_cost{0.0f};
        // Clips must carry every tag of required_tags and none of excluded_tags.
        std::uint32_t required_tags{0};
        std::uint32_t excluded_tags{0};
    };

    /** @brief The frame a search found and its cost; npos when no clip passes the tags. */
    struct motion_match
    {
        std::size_t frame{motion_database::npos};
        float cost{0.0f};
    };

    /**
     * @brief The frame of least cost: the squared distance of its features
     *        from the query, plus the switch cost unless it is the
     *        continuing frame. Skips each run whose box (with the switch
     *        cost, unless it holds the continuing frame) costs no less than
     *        the best found, and stops summing a frame once it does, so it
     *        returns what @ref scan_motion_database returns, the earliest
     *        frame among equals.
     */
    ALPHA_API motion_match search_motion_database(const motion_database& database, const motion_search& search);

    /** @brief The same search over every frame, skipping nothing. */
    ALPHA_API motion_match scan_motion_database(const motion_database& database, const motion_search& search);
} // namespace assets
