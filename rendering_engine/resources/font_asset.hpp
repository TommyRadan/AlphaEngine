// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file font_asset.hpp
 * @brief A distance-field font and its GPU glyph cache, owned through a
 *        reference-counted asset handle.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <assets/glyph_cache.hpp>
#include <assets/sdf_font.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    /**
     * @brief One glyph of a @ref font_asset as text draws it: its metrics at
     *        the face's base size and where its distance field sits on the
     *        GPU.
     */
    struct font_glyph
    {
        assets::sdf_glyph_metrics metrics;
        // The page texture holding the field and its uv rect there; an
        // invalid texture for a blank glyph, which only advances.
        gpu::texture texture{};
        core::math::vec2 uv_min{0.0f, 0.0f};
        core::math::vec2 uv_max{0.0f, 0.0f};
    };

    /**
     * @brief A TrueType face whose glyphs are rasterized as signed distance
     *        fields when text first needs them, cached in atlas pages that
     *        live on the GPU (an @c assets::sdf_font feeding an
     *        @c assets::glyph_cache).
     *
     * Produced by @ref asset_cache::load_font and handed out as a
     * @c std::shared_ptr, keyed on the path: a distance field draws at any
     * size, so every label set in a face shares its one cache whatever size
     * it draws at. @ref glyph returns a codepoint's glyph, rasterizing and
     * packing it on its first use; @ref upload then brings the page
     * textures up to date with what was packed since the last call — one
     * @c r8_unorm texture per page, linear (the field is a distance, not a
     * colour) and sampled bilinearly without mipmaps (a mip level would
     * blend packed neighbours together), created with the page. The pages
     * are never evicted, so a uv rect a label built its quads from stays
     * valid while the asset lives; a glyph that no longer fits (the cache's
     * pages are all full) is reported once and drawn as missing.
     *
     * Not thread-safe: text is laid out on the main thread, and the device
     * uploads are made there too, between frames. The destructor releases
     * the page textures on the device it was given, so they live exactly as
     * long as the last handle.
     *
     * Throws @c std::runtime_error, as @c assets::sdf_font does, when the
     * file cannot be loaded. Non-copyable and non-movable: the GPU handles
     * have a single owner and are freed exactly once.
     */
    struct ALPHA_API font_asset
    {
        font_asset(gpu::device& device, const std::string& filename);
        ~font_asset();

        font_asset(const font_asset&) = delete;
        font_asset& operator=(const font_asset&) = delete;
        font_asset(font_asset&&) = delete;
        font_asset& operator=(font_asset&&) = delete;

        /** @brief The face: its base size, vertical metrics and spread. */
        const assets::sdf_font& face() const noexcept
        {
            return m_face;
        }

        /**
         * @brief The glyph for @p codepoint, rasterized and packed on its
         *        first use, or @c nullptr when the face has none or the
         *        cache has no room left for it. The page texture is current
         *        only after the next @ref upload.
         */
        const font_glyph* glyph(char32_t codepoint);

        /**
         * @brief The glyph at @p index in the face, as shaped text names it
         *        (assets/text_shaping.hpp), rasterized and packed on its
         *        first use; @c nullptr as @ref glyph answers it.
         */
        const font_glyph* glyph_at(std::uint32_t index);

        /**
         * @brief The faces text set in this font falls back to, in order,
         *        for a codepoint this face has no glyph for (see
         *        assets/text_shaping.hpp); a fallback's own fallbacks are not
         *        followed. A label set in the font lays its text out again
         *        with them (@c ui::label::refresh). The font holds them, so
         *        a fallback that holds this font back makes a cycle that is
         *        never freed: a chain points one way.
         */
        void set_fallbacks(std::vector<std::shared_ptr<font_asset>> fallbacks);

        /** @brief The fallbacks @ref set_fallbacks set, in order. */
        const std::vector<std::shared_ptr<font_asset>>& fallbacks() const noexcept
        {
            return m_fallbacks;
        }

        /** @brief Moves with every @ref set_fallbacks, so text laid out with the old chain knows to lay out again. */
        std::uint64_t fallback_revision() const noexcept
        {
            return m_fallback_revision;
        }

        /**
         * @brief The kerning, in pixels at the base size, to add to the pen
         *        between @p left and @p right; looked up once per pair.
         */
        float kerning(char32_t left, char32_t right);

        /**
         * @brief Creates the page textures packed since the last call and
         *        writes the texels packed into existing ones, so every
         *        glyph @ref glyph returned so far can be drawn.
         */
        void upload();

        /** @brief Page textures created so far, in page order. */
        const std::vector<gpu::texture>& pages() const noexcept
        {
            return m_pages;
        }

        /** @brief The CPU side of the cache: what is packed where. */
        const assets::glyph_cache& cache() const noexcept
        {
            return m_cache;
        }

    private:
        // The device the page textures are created on and released through;
        // it outlives the asset.
        gpu::device* m_device;
        assets::sdf_font m_face;
        assets::glyph_cache m_cache;
        std::vector<gpu::texture> m_pages;
        // By glyph index.
        std::unordered_map<std::uint32_t, font_glyph> m_glyphs;
        // Glyph indices the face lacks or the cache had no room for; asked
        // again, they answer null without another rasterization.
        std::unordered_set<std::uint32_t> m_missing;
        std::vector<std::shared_ptr<font_asset>> m_fallbacks;
        std::uint64_t m_fallback_revision{0};
        std::unordered_map<std::uint64_t, float> m_kerning;
        bool m_reported_full{false};
    };
} // namespace rendering_engine
