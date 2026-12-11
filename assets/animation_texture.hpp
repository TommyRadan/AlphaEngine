// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animation_texture.hpp
 * @brief Animation textures: a skinned model's clips baked, frame by
 *        frame, into a texture a vertex stage samples, so many copies of a
 *        character each play their own clip in one instanced draw.
 *
 * **The source** is a @c .animtex.json file:
 * @code
 * {
 *     "format": "alphaengine.animation_texture",
 *     "version": 1,
 *     "model": "models/robot.glb",
 *     "mesh": "Body",
 *     "clips": ["Walk", "Run"],
 *     "frame_rate": 30,
 *     "kind": "palette",
 *     "in_place": false
 * }
 * @endcode
 * @c model names the model by path or GUID; @c mesh the node that draws its
 * skinned geometry (the first node with a skin and a skinned primitive when
 * left out); @c clips the animations baked, in that order (every one, in
 * the file's order, when left out); @c frame_rate the frames a second of
 * each clip, 30 by default, between 1 and 240; @c kind, @c "palette" (the
 * default) or @c "vertices"; @c in_place, when true, bakes each clip in
 * place: the skin's root joint (the first of its joints whose parent is
 * not one of them, a character's hips), and everything under it, loses
 * the drift across the ground its clip carries it by, the straight line
 * from where the clip starts the joint to where it ends it in the model's
 * space, along its ground (X and Z: glTF's +Y is up, whatever the joint's
 * parents turn it by), keeping every other motion, so a copy walks on the
 * spot and the code that places it moves it at the travel each clip
 * records (@ref animation_texture_clip::drift; false by default).
 *
 * **Palette textures** hold, for every frame of every clip, the joint
 * palette the mesh is skinned with, as the CPU animator gives it
 * (@c runtime::animation::skeleton::skin_matrices, in the space of the mesh's
 * node): a texel row a frame, three RGBA32F texels a palette entry, the
 * rows of its 3x4 matrix (the fourth row is (0, 0, 0, 1)).
 *
 * **Vertex textures** (vertex animation textures) hold, for every frame,
 * each vertex of the mesh's first skinned primitive skinned by that
 * frame's palette: two RGBA32F texels a vertex, its position (w 1) and
 * its normal (w 0), so a small mesh's vertex stage reads two texels in
 * place of four palette entries. A mesh of more than
 * @ref max_animation_texture_vertices vertices bakes no vertex texture.
 *
 * **Frames.** A clip of duration @c d takes @c n = max(2, ceil(d *
 * frame_rate) + 1) rows, frame @c f at @c f * d / (n - 1) seconds, so its
 * first row is its start and its last its end; its rows follow the clips
 * before it. @ref sample_animation_palette is the CPU twin of the vertex
 * stage's lookup: the two rows around a time blended linearly.
 *
 * **Bounds.** Each clip carries the box of the mesh's skinned primitives
 * over its frames, in the mesh's space, which bounds a copy playing it.
 *
 * The asset database claims the source by its @c .animtex.json extension
 * for the @c animation_texture importer; the cook bakes it from the model
 * it names into its binary form (@ref write_animation_texture,
 * @c cooked/<guid>.aanimtex), which @ref read_animation_texture reads, and
 * loose content bakes it as it loads. Everything is in the model file's
 * own coordinate system, as its meshes are.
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
#include <core/math/aabb.hpp>
#include <core/math/math.hpp>

namespace assets
{
    struct gltf_document;

    /** @brief The format name an animation texture source carries. */
    inline constexpr std::string_view animation_texture_format = "alphaengine.animation_texture";

    /** @brief The version of the source this build reads. */
    inline constexpr int animation_texture_version = 1;

    /** @brief The extension the asset database claims a source by. */
    inline constexpr std::string_view animation_texture_extension = ".animtex.json";

    /** @brief The widest and tallest texture a bake makes: every backend's limit, WebGPU's included. */
    inline constexpr std::uint32_t max_animation_texture_size = 8192;

    /** @brief The most vertices a vertex texture holds: two texels each across @ref max_animation_texture_size. */
    inline constexpr std::uint32_t max_animation_texture_vertices = max_animation_texture_size / 2;

    /** @brief What an animation texture holds (see the file notes). */
    enum class animation_texture_kind : std::uint8_t
    {
        palette,
        vertices,
    };

    /** @brief A @c .animtex.json source (see the file notes). */
    struct animation_texture_source
    {
        std::string model;
        std::string mesh;
        std::vector<std::string> clips;
        float frame_rate{30.0f};
        animation_texture_kind kind{animation_texture_kind::palette};
        bool in_place{false};
    };

    /**
     * @brief Reads a source's text; @c std::nullopt, with @p error set when
     *        non-null, when it is not one. @p label names it in the warnings
     *        logged.
     */
    ALPHA_API std::optional<animation_texture_source>
    parse_animation_texture_source(std::string_view text, std::string_view label = {}, std::string* error = nullptr);

    /** @brief One clip's rows of an animation texture. */
    struct animation_texture_clip
    {
        std::string name;
        /** @brief Its length, in seconds. */
        float duration{0.0f};
        /** @brief Its first row. */
        std::uint32_t first_frame{0};
        /** @brief Its rows, two at least. */
        std::uint32_t frame_count{0};
        /** @brief The box of the mesh over its frames, in the mesh's space. */
        core::math::aabb bounds{};
        /**
         * @brief The travel across the ground, in metres a second of the
         *        clip, that a bake in place took off it, in the model's space
         *        (+Y up); zero for a clip not baked in place.
         */
        core::math::vec3 drift{};

        /** @brief Seconds between two of its rows. */
        float frame_step() const noexcept
        {
            return frame_count > 1 ? duration / static_cast<float>(frame_count - 1) : 0.0f;
        }
    };

    /** @brief A baked animation texture (see the file notes). */
    struct animation_texture
    {
        animation_texture_kind kind{animation_texture_kind::palette};
        /** @brief Texels across: three a palette entry, or two a vertex. */
        std::uint32_t width{0};
        /** @brief Rows: every clip's frames. */
        std::uint32_t height{0};
        /** @brief Palette entries (a palette texture) or vertices (a vertex texture) a row holds. */
        std::uint32_t entries{0};
        /** @brief The frames a second it was baked at. */
        float frame_rate{30.0f};
        /** @brief RGBA32F texels, row by row: @c width * @c height * 4 floats. */
        std::vector<float> texels;
        std::vector<animation_texture_clip> clips;

        /** @brief The clip named @p name, or none. */
        std::optional<std::size_t> find_clip(std::string_view name) const noexcept;

        /** @brief The box of the mesh over every clip, in the mesh's space. */
        core::math::aabb bounds() const noexcept;
    };

    /**
     * @brief Bakes @p source from @p document, the model it names (see the
     *        file notes); @c std::nullopt, with @p error set when non-null,
     *        when the model has no such mesh or clip, the mesh is not skinned,
     *        or the texture would be larger than the backends allow.
     */
    ALPHA_API std::optional<animation_texture>
    bake_animation_texture(const animation_texture_source& source, const gltf_document& document, std::string* error);

    /**
     * @brief The row position of @p time in @p clip: its time clamped to the
     *        clip (wrapped into it when @p loop) over its frame step, the CPU
     *        twin of the vertex stage's.
     */
    ALPHA_API float animation_texture_row(const animation_texture_clip& clip, float time, bool loop) noexcept;

    /**
     * @brief The palette of @p texture, a palette texture, for clip @p clip at
     *        @p time: its two rows around the time blended linearly, as the
     *        vertex stage blends them. @p out is resized to the palette.
     */
    ALPHA_API void sample_animation_palette(
        const animation_texture& texture, std::size_t clip, float time, bool loop, std::vector<core::math::mat4>& out);

    /**
     * @brief Vertex @p vertex of @p texture, a vertex texture, for clip
     *        @p clip at @p time: its position and normal, blended as the
     *        vertex stage blends them.
     */
    ALPHA_API void sample_animation_vertex(const animation_texture& texture,
                                           std::size_t clip,
                                           float time,
                                           bool loop,
                                           std::size_t vertex,
                                           core::math::vec3& position,
                                           core::math::vec3& normal);

    /** @brief @p texture in its binary form, as the cook writes it. */
    ALPHA_API std::vector<std::byte> write_animation_texture(const animation_texture& texture);

    /** @brief The texture in @p bytes; @c std::nullopt, with @p error set when non-null, when it is not one. */
    ALPHA_API std::optional<animation_texture> read_animation_texture(std::span<const std::byte> bytes,
                                                                      std::string* error = nullptr);
} // namespace assets
