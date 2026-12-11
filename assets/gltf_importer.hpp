// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gltf_importer.hpp
 * @brief glTF 2.0 importer: turns a .gltf / .glb file into a CPU
 *        description — geometry per primitive (static and skinned, with
 *        its morph targets), material descriptions, textures with their
 *        samplers, image references with their decoded pixels, the node
 *        hierarchy, skins and animations.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <assets/color.hpp>
#include <assets/face_rig.hpp>
#include <assets/humanoid_rig.hpp>
#include <assets/image.hpp>
#include <assets/mesh_data.hpp>
#include <assets/strands.hpp>
#include <assets/texture_sampler.hpp>
#include <core/export.hpp>
#include <core/math/curve.hpp>
#include <core/math/math.hpp>

namespace assets
{
    /** @brief "No index": a primitive without a material, a node without a parent, a slot without a texture. */
    inline constexpr std::size_t gltf_npos = static_cast<std::size_t>(-1);

    /** @brief Knobs for @ref import_gltf. */
    struct gltf_import_options
    {
        // Colour space the base-colour (albedo) images were authored in.
        // glTF mandates sRGB; override only for an asset that breaks the
        // spec. Emissive maps are always sRGB and the normal / metallic-
        // roughness / occlusion data maps always linear.
        color_space base_color_space{color_space::srgb};

        // Derive tangents (via @ref generate_tangents) for primitives that
        // ship none. Off, such primitives get a constant placeholder
        // tangent, which is only acceptable when no normal map reads it.
        bool generate_missing_tangents{true};

        // Import each primitive's TEXCOORD_1 as its lightmap UVs
        // (@ref mesh_data::lightmap_uvs), when it has one inside [0, 1]. Off
        // by default: a second set of UVs is as often a detail map's.
        bool lightmap_uvs{false};
    };

    /**
     * @brief One TRIANGLES primitive of a glTF mesh as CPU geometry: a
     *        @ref vertex_position_uv_normal_tangent record per vertex (or,
     *        for a primitive with JOINTS_0 / WEIGHTS_0, a
     *        @ref vertex_position_uv_normal_tangent_skin one) and 32-bit
     *        indices.
     */
    struct gltf_primitive
    {
        // "gltf:<canonical path>#mesh<i>/prim<j>": names the geometry by the
        // file's canonical identity and the primitive's mesh / primitive
        // indices, so the same file loaded twice (or through two spellings)
        // yields the same key and an upload keyed on it is shared.
        std::string key;

        // The records and indices. Its bounds are the POSITION accessor's
        // min / max when the file supplies them (the spec requires it);
        // otherwise they are left unset for @c mesh_data::compute_bounds.
        mesh_data geometry;

        // Whether @ref geometry carries joint indices and weights (the
        // skinned record). A node with a skin draws such a primitive
        // skinned; anywhere else it draws rigid, in its bind pose.
        bool skinned{false};

        // Index into @ref gltf_document::materials, or @ref gltf_npos when
        // the primitive names none (glTF's default material applies).
        std::size_t material{gltf_npos};
    };

    /**
     * @brief The strands of one glTF mesh: its LINES and LINE_STRIP
     *        primitives, read as assets/strands.hpp describes.
     */
    struct gltf_strands
    {
        // "gltf:<canonical path>#mesh<i>/strands".
        std::string key;

        // Every line primitive of the mesh, in primitive order.
        strand_set strands;

        // Index into @ref gltf_document::primitives of the mesh's first
        // TRIANGLES primitive, which the roots are bound to, or
        // @ref gltf_npos when the mesh has none (the roots stay unbound).
        std::size_t scalp{gltf_npos};
    };

    /** @brief One glTF node: a name, a local TRS pose and its links. */
    struct gltf_node
    {
        std::string name;

        // Index into @ref gltf_document::nodes, or @ref gltf_npos for a root.
        std::size_t parent{gltf_npos};

        // Indices into @ref gltf_document::nodes, in file order.
        std::vector<std::size_t> children;

        // Local pose in the file's own coordinate system (+Y up, right-
        // handed); a node authored as a matrix is decomposed into TRS.
        core::math::vec3 translation{0.0f, 0.0f, 0.0f};
        core::math::quat rotation{};
        core::math::vec3 scale{1.0f, 1.0f, 1.0f};

        // Indices into @ref gltf_document::primitives drawn at this node.
        std::vector<std::size_t> primitives;

        // Index into @ref gltf_document::strands of the strands drawn at this
        // node, or @ref gltf_npos.
        std::size_t strands{gltf_npos};

        // Index into @ref gltf_document::skins deforming this node's skinned
        // primitives, or @ref gltf_npos.
        std::size_t skin{gltf_npos};

        // The morph-target weights this node's primitives are drawn with
        // when nothing animates them: the node's own @c weights, else its
        // mesh's; empty when the file gives neither (every weight 0).
        std::vector<float> weights;
    };

    /**
     * @brief An image a texture samples: where it comes from and, once
     *        decoded, its RGBA8 pixels.
     *
     * An image with a file of its own names that file (resolved against the
     * glTF file's directory), so whoever uploads it can share the upload
     * with every other loader of the file. One embedded in a GLB chunk or a
     * data URI has no file; @ref key names it instead, by the model's
     * identity plus the image index (@c "gltf:<canonical path>#image<i>").
     */
    struct gltf_image
    {
        // The image's own file, or empty for an embedded image.
        std::filesystem::path file;

        // The identity of an embedded image; empty for a file.
        std::string key;

        // The decoded pixels: set for every image a texture references,
        // unless it could not be decoded (warned about).
        std::optional<image> pixels;
    };

    /**
     * @brief One glTF texture: the image it samples, the colour space its
     *        materials sample it in and its sampler.
     */
    struct gltf_texture
    {
        // Index into @ref gltf_document::images, or @ref gltf_npos when the
        // texture has no image source the importer reads (warned about).
        std::size_t image{gltf_npos};

        // Colour for a texture sampled as base colour (in
        // @ref gltf_import_options::base_color_space) or as an sRGB colour
        // (emissive, sheen colour, specular colour), linear for a data map;
        // colour wins when a texture is, unusually, sampled both ways. A
        // slot that reads alpha alone (sheen roughness, specular) shares a
        // colour texture without conflict, sRGB leaving alpha linear.
        color_space space{color_space::srgb};

        // The texture's glTF sampler: wrapS and wrapT as the U and V wrap
        // modes, magFilter, and minFilter as the minification and mip
        // filters (NEAREST and LINEAR read the base level alone). A texture
        // without a sampler, or a filter the file leaves to the viewer, gets
        // the default: repeat, and linear filtering within and between
        // levels.
        texture_sampler sampler{};
    };

    // How a glTF material's alpha is read (the material's @c alphaMode):
    // ignored (@c opaque), compared with @ref gltf_material::alpha_cutoff
    // to cut the surface out (@c mask), or blended over what is behind it
    // (@c blend).
    enum class gltf_alpha_mode
    {
        opaque,
        mask,
        blend,
    };

    /** @brief A glTF material's @c KHR_materials_clearcoat: a clear layer over it. */
    struct gltf_clearcoat
    {
        /** @brief How much of the layer there is, 0 to 1 (@c clearcoatFactor). */
        float factor{0.0f};
        /** @brief Its R channel scales @ref factor (@c clearcoatTexture). */
        std::size_t texture{gltf_npos};
        /** @brief The layer's roughness (@c clearcoatRoughnessFactor). */
        float roughness_factor{0.0f};
        /** @brief Its G channel scales @ref roughness_factor (@c clearcoatRoughnessTexture). */
        std::size_t roughness_texture{gltf_npos};
        /** @brief The layer's own normal map (@c clearcoatNormalTexture). */
        std::size_t normal_texture{gltf_npos};
        /** @brief Scales the X and Y of @ref normal_texture's normals (its @c scale); 1 without one. */
        float normal_scale{1.0f};
    };

    /** @brief A glTF material's @c KHR_materials_sheen: the back-scattering of cloth. */
    struct gltf_sheen
    {
        /** @brief The sheen's colour, linear (@c sheenColorFactor); black for none. */
        core::math::vec3 color_factor{0.0f, 0.0f, 0.0f};
        /** @brief Its RGB scales @ref color_factor; sRGB (@c sheenColorTexture). */
        std::size_t color_texture{gltf_npos};
        /** @brief The sheen's roughness (@c sheenRoughnessFactor). */
        float roughness_factor{0.0f};
        /** @brief Its A channel scales @ref roughness_factor (@c sheenRoughnessTexture). */
        std::size_t roughness_texture{gltf_npos};
    };

    /** @brief A glTF material's @c KHR_materials_anisotropy: specular stretched along a direction. */
    struct gltf_anisotropy
    {
        /** @brief How far the highlight stretches, 0 to 1 (@c anisotropyStrength). */
        float strength{0.0f};
        /** @brief The direction's angle from the tangent, in radians, counter-clockwise (@c anisotropyRotation). */
        float rotation{0.0f};
        /**
         * @brief RG: the direction in tangent space, mapped from [0, 1] to
         *        [-1, 1]; B: scales @ref strength (@c anisotropyTexture).
         */
        std::size_t texture{gltf_npos};
    };

    /** @brief A glTF material's @c KHR_materials_specular: the strength and colour of its dielectric specular. */
    struct gltf_specular
    {
        /** @brief Scales the dielectric specular (@c specularFactor). */
        float factor{1.0f};
        /** @brief Its A channel scales @ref factor (@c specularTexture). */
        std::size_t texture{gltf_npos};
        /** @brief Tints the dielectric specular at normal incidence, linear (@c specularColorFactor). */
        core::math::vec3 color_factor{1.0f, 1.0f, 1.0f};
        /** @brief Its RGB scales @ref color_factor; sRGB (@c specularColorTexture). */
        std::size_t color_texture{gltf_npos};
    };

    /** @brief A glTF material's @c KHR_materials_transmission: light passing through a thin surface. */
    struct gltf_transmission
    {
        /** @brief How much light passes through, 0 to 1 (@c transmissionFactor). */
        float factor{0.0f};
        /** @brief Its R channel scales @ref factor (@c transmissionTexture). */
        std::size_t texture{gltf_npos};
    };

    /** @brief A glTF material's @c KHR_materials_volume: the medium inside a closed mesh. */
    struct gltf_volume
    {
        /** @brief The volume's thickness under the surface, in the mesh's units (@c thicknessFactor). */
        float thickness_factor{0.0f};
        /** @brief Its G channel scales @ref thickness_factor (@c thicknessTexture). */
        std::size_t thickness_texture{gltf_npos};
        /** @brief How far light travels in the medium before it is tinted to @ref attenuation_color; infinite for none.
         */
        float attenuation_distance{std::numeric_limits<float>::infinity()};
        /** @brief The colour white light turns after @ref attenuation_distance, linear (@c attenuationColor). */
        core::math::vec3 attenuation_color{1.0f, 1.0f, 1.0f};
    };

    /** @brief A glTF material's @c KHR_materials_diffuse_transmission: diffuse light through a thin surface. */
    struct gltf_diffuse_transmission
    {
        /** @brief How much light passes through diffusely, 0 to 1 (@c diffuseTransmissionFactor). */
        float factor{0.0f};
        /** @brief Its A channel scales @ref factor (@c diffuseTransmissionTexture). */
        std::size_t texture{gltf_npos};
        /** @brief The colour of the light that passes, linear (@c diffuseTransmissionColorFactor). */
        core::math::vec3 color_factor{1.0f, 1.0f, 1.0f};
        /** @brief Its RGB scales @ref color_factor; sRGB (@c diffuseTransmissionColorTexture). */
        std::size_t color_texture{gltf_npos};
    };

    /**
     * @brief Everything the importer knows about one glTF material: its
     *        factors and the textures of its slots.
     *
     * The factors are glTF's (linear, unquantised). The slots name entries
     * of @ref gltf_document::textures; each is sampled in the colour space
     * the slot implies (base colour in @ref base_color_space, emissive and
     * the extensions' colour slots sRGB, the rest linear), which may differ
     * from the texture's own
     * @ref gltf_texture::space when a texture is sampled both ways. The
     * packed metallic-roughness texture is glTF's R occlusion / G
     * roughness / B metallic layout; its R channel is the occlusion only
     * when @ref occlusion_texture samples the same image.
     */
    struct gltf_material
    {
        std::string name;

        core::math::vec4 base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
        float metallic_factor{1.0f};
        float roughness_factor{1.0f};
        core::math::vec3 emissive_factor{0.0f, 0.0f, 0.0f};

        // KHR_materials_emissive_strength multiplier; 1 when absent.
        float emissive_strength{1.0f};

        // Colour space @ref base_color_texture is sampled in (from the
        // import options); the other slots' spaces are fixed by the spec.
        color_space base_color_space{color_space::srgb};

        // Indices into @ref gltf_document::textures, or @ref gltf_npos for
        // an empty slot.
        std::size_t base_color_texture{gltf_npos};
        std::size_t metallic_roughness_texture{gltf_npos};
        std::size_t normal_texture{gltf_npos};
        std::size_t occlusion_texture{gltf_npos};
        std::size_t emissive_texture{gltf_npos};

        // occlusionTexture.strength; 1 without an occlusion texture.
        float occlusion_strength{1.0f};

        // alphaMode, and alphaCutoff (0.5 unless the file names one; read
        // only for @c mask).
        gltf_alpha_mode alpha_mode{gltf_alpha_mode::opaque};
        float alpha_cutoff{0.5f};

        // doubleSided: both faces are drawn, so back faces are not culled.
        bool double_sided{false};

        // The KHR_materials_* extensions the importer reads, each set when
        // the material uses it; their textures name entries of
        // gltf_document::textures as the slots above do. A model's standard
        // material draws every one (rendering_engine/resources/gltf_model.cpp).
        std::optional<gltf_clearcoat> clearcoat;
        std::optional<gltf_sheen> sheen;
        std::optional<gltf_anisotropy> anisotropy;
        std::optional<gltf_specular> specular;
        std::optional<gltf_transmission> transmission;
        std::optional<gltf_volume> volume;
        std::optional<gltf_diffuse_transmission> diffuse_transmission;
        // KHR_materials_ior: the index of refraction of its dielectric
        // part; 1.5 when absent (an F0 of 0.04).
        std::optional<float> ior;
    };

    /**
     * @brief One glTF skin: the joints that deform a mesh, in the order its
     *        vertices' joint indices count them, and their inverse bind
     *        matrices.
     */
    struct gltf_skin
    {
        std::string name;

        // Palette entry -> index into @ref gltf_document::nodes, or
        // @ref gltf_npos for an entry that names no node.
        std::vector<std::size_t> joints;

        // One per palette entry when the file supplies them (the spec
        // defaults them to identity), possibly fewer.
        std::vector<core::math::mat4> inverse_bind_matrices;
    };

    /**
     * @brief The keyframed channels one glTF animation drives on one node.
     *        A channel with no keys is not animated.
     */
    struct gltf_node_track
    {
        // Index into @ref gltf_document::nodes.
        std::size_t node{gltf_npos};

        core::math::curve<core::math::vec3> translation;
        core::math::curve<core::math::quat> rotation;
        core::math::curve<core::math::vec3> scale;

        // The node's morph-target weights: one curve per target of its
        // mesh, in target order, or none when the animation does not drive
        // them.
        std::vector<core::math::curve<float>> weights;
    };

    /**
     * @brief A named moment of an animation (a footstep, a hit), authored in
     *        the model's meta rather than the glTF file
     *        (assets/model_animation.hpp) and carried by the cooked model.
     */
    struct gltf_animation_event
    {
        // Seconds from the start of the animation.
        float time{0.0f};
        std::string name;
        // What the event carries for its listeners; may be empty.
        std::string data;
    };

    /**
     * @brief One glTF animation: translation, rotation, scale and
     *        morph-target weight channels with their step / linear /
     *        cubic-spline sampling, grouped into one track per node, and the
     *        events its model's meta gives it. Times are in seconds.
     */
    struct gltf_animation
    {
        std::string name;
        std::vector<gltf_node_track> tracks;
        std::vector<gltf_animation_event> events;
    };

    /**
     * @brief A glTF file as CPU data, from @ref import_gltf.
     *
     * Every vector is index-aligned with the file's own array except
     * @ref primitives, which lists only the primitives that imported
     * (TRIANGLES ones whose attributes could be read; others are skipped
     * with a warning and never referenced from a node).
     */
    struct gltf_document
    {
        // The path the file was imported from, for log lines.
        std::filesystem::path path;

        // "gltf:<canonical path>": the stable identity every key of the
        // file hangs off.
        std::string identity;

        std::vector<gltf_node> nodes;

        // The nodes to instantiate: the default scene's roots (or the first
        // scene's, or every parentless node when the file declares no scene).
        std::vector<std::size_t> root_nodes;

        std::vector<gltf_primitive> primitives;
        std::vector<gltf_strands> strands;
        std::vector<gltf_material> materials;
        std::vector<gltf_texture> textures;
        std::vector<gltf_image> images;
        std::vector<gltf_skin> skins;
        std::vector<gltf_animation> animations;

        // The node each bone of the humanoid rig is, as the model's meta maps
        // them (assets/model_animation.hpp); empty when it maps none.
        humanoid_map humanoid;

        // The face rig the model's meta maps (assets/face_rig.hpp); not
        // present when it maps none.
        face_map face;
    };

    /**
     * @brief Imports the .gltf / .glb at @p path, read through the VFS.
     *
     * Handles external buffer and image files (resolved relative to the glTF
     * file), GLB binary chunks and base64 data URIs. Each TRIANGLES primitive
     * becomes @ref vertex_position_uv_normal_tangent geometry — flat normals
     * are generated when the file has none (its tangents are then ignored,
     * as the spec requires), tangents are taken from the file or derived; a
     * primitive with JOINTS_0 / WEIGHTS_0 becomes
     * @ref vertex_position_uv_normal_tangent_skin geometry, its weights
     * renormalised to sum to 1. A primitive's morph targets become its
     * @ref mesh_data::morph_targets, named from the mesh's
     * @c extras.targetNames when it has them. A mesh's LINES and LINE_STRIP
     * primitives become its @ref gltf_strands, bound to its first TRIANGLES
     * primitive. Every image a texture references is decoded;
     * an undecodable one is warned about and left without pixels. Touches
     * nothing but the file system and the CPU, so it is safe on any thread:
     * the renderer's asynchronous loads run it on the worker pool. Throws
     * @c std::runtime_error (after logging) when the file cannot be parsed,
     * its buffers cannot be loaded, or it fails validation.
     */
    ALPHA_API gltf_document import_gltf(const std::filesystem::path& path, const gltf_import_options& options = {});
} // namespace assets
