// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file icon_atlas.hpp
 * @brief Icon atlases: a texture and the named rects of it that rich text
 *        draws inline, read from a @c .icons.json file.
 *
 * An icon atlas file is a JSON object:
 * @code
 * {
 *     "format": "alphaengine.icons", "version": 1,
 *     "texture": "ui/icons.png",
 *     "icons": { "coin": [0, 0, 32, 32], "heart": [32, 0, 32, 32] }
 * }
 * @endcode
 * @c texture is the texture's content path, and each of @c icons a name
 * and its rect in the texture's pixels, @c [x, y, width, height] from its
 * top-left corner. A rich label's @c [icon=coin] draws that rect as tall
 * as its text (rendering_engine/ui/rich_text.hpp).
 *
 * The asset database claims the file by its @c .icons.json extension (the
 * @c icon_atlas importer, assets/asset_database.hpp), and the cook copies
 * it with the texture it names.
 */

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>

namespace assets
{
    /** @brief One icon's rect in its atlas's texture, in pixels from the top-left corner. */
    struct icon_rect
    {
        float x{0.0f};
        float y{0.0f};
        float width{0.0f};
        float height{0.0f};

        bool operator==(const icon_rect&) const = default;
    };

    /** @brief An icon atlas: its texture's path and its icons by name. */
    struct icon_atlas
    {
        std::string texture;
        std::map<std::string, icon_rect, std::less<>> icons;
    };

    /**
     * @brief Reads an icon atlas file (see the file comment); nothing, with
     *        @p error naming what is wrong, for one that is not.
     */
    ALPHA_API std::optional<icon_atlas> parse_icon_atlas(std::string_view text, std::string& error);
} // namespace assets
