// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cooked_model.hpp
 * @brief The engine's own model format: an imported glTF document as the
 *        cook step writes it, read back without parsing glTF.
 *
 * A cooked model holds everything @c assets::import_gltf produces —
 * the node hierarchy and root nodes with their morph-target weights, every
 * primitive's vertex records, indices, bounds, material, levels of detail
 * (@ref mesh_data::lods), morph targets (@ref mesh_data::morph_targets),
 * lightmap UVs (@ref mesh_data::lightmap_uvs), clusters
 * (@ref mesh_data::clusters) and cluster hierarchy
 * (@ref mesh_data::cluster_hierarchy) and signed distance field
 * (@ref mesh_data::distance_field),
 * the materials, the textures with their samplers, the skins and the
 * animation tracks with their weight curves and events, each animation as
 * its curves or compressed (assets/animation_compression.hpp) — as
 * little-endian binary after the magic @c "AEMODEL\0" and a format version. Its images come in two kinds: one
 * with a file of its own is written as that file's path relative to the
 * content root, which a reader resolves (to the cooked texture, in a cooked
 * build) and decodes; one embedded in the glTF (a GLB chunk, a data URI) is
 * written with its RGBA8 pixels. The keys of the primitives and embedded
 * images, which the asset cache shares uploads under, are written as the
 * part after the identity (@c "mesh0/prim0") and rebuilt from the source
 * file's identity on read, so a model read from its cooked form keys its
 * meshes exactly as importing the glTF does, and the mesh references in
 * scene files resolve either way.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/animation_compression.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>

namespace assets
{
    /**
     * @brief The format version @ref write_cooked_model writes; @ref read_cooked_model
     *        reads it and every earlier one (version 1 has no levels of detail,
     *        versions 1 and 2 no morph targets or weights, versions 1 to 3
     *        no lightmap UVs, versions 1 to 4 no material extensions:
     *        the @c KHR_materials_* data of @ref gltf_material, versions
     *        1 to 5 no texture samplers, so their textures read with the
     *        default @ref gltf_texture::sampler, versions 1 to 6 no
     *        clusters, @ref mesh_data::clusters, versions 1 to 7 no
     *        animation events or compressed animations, versions 1 to 8
     *        no cluster hierarchy, @ref mesh_data::cluster_hierarchy, nor
     *        the clusters' errors, versions 1 to 9 no humanoid rig,
     *        versions 1 to 10 no cluster pages, @ref mesh_data::cluster_pages,
     *        versions 1 to 11 no distance fields,
     *        @ref mesh_data::distance_field, versions 1 to 12 no
     *        surface cards, @ref mesh_data::surface_cards, versions 1
     *        to 13 no face rig, @ref gltf_document::face, and versions 1
     *        to 14 no strands, @ref gltf_document::strands).
     */
    inline constexpr uint32_t cooked_model_version = 15;

    /**
     * @brief The bytes a cooked model with cluster pages ends in: where its
     *        page section starts, a 64-bit offset, and the magic
     *        @c "AEPAGES\0".
     *
     * A model whose geometry has cluster pages (@ref mesh_data::cluster_pages)
     * holds their payloads after the document, back to back, each at its
     * @ref cluster_page::offset from the section's start, then this
     * trailer; @ref read_cooked_model reads the document and leaves the
     * payloads where they are, so a renderer reads each page as a range of
     * the file when it needs it.
     */
    inline constexpr std::size_t cooked_model_trailer_size = 16;

    /**
     * @brief Where the page section of the cooked model whose last bytes are
     *        @p trailer starts (the size of its document), or
     *        @c std::nullopt when they are not a page section's trailer.
     *        @p trailer may be the whole model.
     */
    std::optional<uint64_t> cooked_model_page_section(std::span<const std::byte> trailer) noexcept;

    /**
     * @brief @p document in the cooked model format.
     *
     * @p content_root is the directory the document's image files are
     * written relative to; an image file outside it is written by its
     * absolute path, which a reader can still open. An image file inside it
     * is written behind the VFS prefix @p path_prefix when one is given
     * (@c engine: @c engine:/textures/a.png, for a model of the engine's
     * content, assets/engine_content.hpp). Pixels of an image with a file
     * are not written (the file, or its cooked texture, holds them).
     *
     * @p compressed holds, per animation of the document in order, the
     * compressed form @ref compress_animation made of it, written in place of
     * its curves; an animation past its end, or with none, is written as its
     * curves. Reading the model back decompresses it (@ref
     * decompress_animation), so the reader sees ordinary curves either way.
     */
    std::vector<std::byte> write_cooked_model(const gltf_document& document,
                                              const std::filesystem::path& content_root,
                                              std::string_view path_prefix = {},
                                              std::span<const std::optional<compressed_animation>> compressed = {});

    /**
     * @brief Turns an image file a cooked model names into its pixels:
     *        handed the path as the model wrote it, returns the decoded image
     *        or @c std::nullopt when it cannot.
     */
    using cooked_image_loader = std::function<std::optional<image>(const std::string& path)>;

    /**
     * @brief Reads a cooked model from @p bytes back into the document
     *        @c import_gltf would have made of its source.
     *
     * @p bytes is the whole model, or its document alone (the bytes before
     * its page section, @ref cooked_model_page_section); the cluster pages'
     * payloads are left in the file, their @ref cluster_page::bytes empty.
     *
     * @p source is the source glTF's path as the engine names it (through
     * the VFS); its canonical identity (@c core::vfs::canonical_key) becomes
     * the document's identity and the prefix of every key. Each image with a
     * file is decoded through @p load_image, and one that fails is warned
     * about and left without pixels, as the importer does. Throws
     * @c std::runtime_error (after logging) on bytes that are not a cooked
     * model of a version this build reads, or that end early.
     */
    gltf_document read_cooked_model(std::string_view bytes,
                                    const std::filesystem::path& source,
                                    const cooked_image_loader& load_image);
} // namespace assets
