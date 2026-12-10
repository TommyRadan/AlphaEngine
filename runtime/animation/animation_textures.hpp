// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animation_textures.hpp
 * @brief Loading animation textures (assets/animation_texture.hpp): a
 *        model's clips baked frame by frame for the vertex stage of a
 *        GPU-animated crowd.
 *
 * In cooked content a texture is read from the file the cook baked
 * (@c cooked/<guid>.aanimtex); in loose content it is baked from the model
 * its source names as it loads. Either way it is read once while anything
 * holds it. Main thread.
 */

#pragma once

#include <memory>
#include <string>

#include <assets/animation_texture.hpp>
#include <core/export.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace runtime::animation
{
    /**
     * @brief The animation texture whose @c .animtex.json source
     *        @p reference names, by path or GUID (looked up in @p database),
     *        shared while held; null, with @p error set when non-null, when it
     *        cannot be read or baked.
     */
    ALPHA_API std::shared_ptr<const assets::animation_texture> load_animation_texture(
        const std::string& reference, const assets::asset_database* database = nullptr, std::string* error = nullptr);
} // namespace runtime::animation
