// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file face_asset.hpp
 * @brief A face asset: a face's expressions, each a set of weights over the
 *        shapes of the face rig (assets/face_rig.hpp), read from a
 *        `.face.json` file with no device.
 *
 * A face file:
 * @code{.json}
 * {
 *     "format": "alphaengine.face",
 *     "version": 1,
 *     "expressions": {
 *         "smile": { "mouthSmileLeft": 1, "mouthSmileRight": 1, "cheekSquintLeft": 0.4, "cheekSquintRight": 0.4 },
 *         "surprise": { "browInnerUp": 1, "eyeWideLeft": 0.8, "eyeWideRight": 0.8, "jawOpen": 0.3 }
 *     },
 *     "visemes": {
 *         "aa": { "jawOpen": 0.8, "mouthStretchLeft": 0.1, "mouthStretchRight": 0.1 },
 *         "PP": { "mouthClose": 0.5, "mouthPressLeft": 0.6, "mouthPressRight": 0.6 }
 *     }
 * }
 * @endcode
 *
 * An expression names shapes by ARKit's names (@ref face_shape_name), each
 * with a weight from 0 to 1, so one face file drives every model whose meta
 * maps the face rig. An animator's face blends its expressions by their own
 * weights (runtime/animation/face.hpp). @c visemes gives the visemes
 * (assets/visemes.hpp) their poses on this face, as weights over the same
 * shapes; a viseme it leaves out takes its @ref default_viseme_pose. An
 * @c "editor" field anywhere is
 * left for the tools and never read here.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <array>

#include <assets/face_rig.hpp>
#include <assets/visemes.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief The ending of a face file's name. */
    inline constexpr std::string_view face_extension = ".face.json";

    /** @brief Whether @p path names a face file, by its @c .face.json ending (in any case). */
    ALPHA_API bool is_face_path(std::string_view path) noexcept;

    /** @brief One expression: its name and the weight it gives each shape it names. */
    struct face_expression
    {
        std::string name;
        std::vector<std::pair<face_shape, float>> weights;
    };

    /**
     * @brief A face asset: its expressions, in the order of their names, and
     *        the poses it gives visemes.
     */
    struct ALPHA_API face_asset
    {
        std::vector<face_expression> expressions;

        /** @brief The pose of each viseme the file gives one; the others take @ref default_viseme_pose. */
        std::array<std::optional<face_pose>, viseme_count> visemes;

        /** @brief The expression named @p name, or null. */
        const face_expression* find_expression(std::string_view name) const noexcept;

        /** @brief The pose viseme @p v takes on this face: the file's, else @ref default_viseme_pose. */
        const face_pose& viseme_pose(viseme v) const;
    };

    /**
     * @brief Reads a face file's @p text, or returns @c std::nullopt with
     *        the reason, naming @p label, in @p error: not a JSON object, not
     *        of the face format or of a version this build reads, an
     *        @c expressions or @c visemes that is not an object of objects, a
     *        viseme that is not one, a shape the face rig does not have, or a
     *        weight that is not a number from 0 to 1.
     */
    ALPHA_API std::optional<face_asset>
    parse_face_asset(std::string_view text, std::string_view label, std::string& error);
} // namespace assets
