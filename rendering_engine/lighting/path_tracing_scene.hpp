// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file path_tracing_scene.hpp
 * @brief The scene the reference path tracer traces through its software
 *        bounding volume hierarchy: the placed triangles of the world's
 *        meshes in world space, each naming its material's record, in the
 *        order of their hierarchy (assets/bvh.hpp), as
 *        @c shaders/passes/path_trace.hlsl reads them. Device-free and
 *        unit-tested.
 *
 * Each mesh a ray of the hardware scene would see, shadow caster or not
 * (@c ray_traceable with its @c shadowless), whose geometry kept its
 * triangles (@c mesh_asset::trace_triangles) adds them, placed by its world
 * matrix, so both traversals trace the same meshes; a skinned or morphed
 * mesh is left out and counted, as is one whose geometry kept none. A
 * material is read as the standard material's factors and, given a
 * @ref path_tracing_map_resolver, the slots of its maps in the device's
 * bindless tables (@ref pack_path_tracing_material), any other material as
 * a grey diffuse surface. Each triangle keeps its corners' texture
 * coordinates (@c mesh_asset::trace_uvs) and the tangent frame they span
 * (@ref path_tracing_tangent_frame), which a hit's maps are read and its
 * normal map turned through. The scene's signature changes with anything
 * the image depends on, so the tracer restarts its accumulation and builds
 * the scene again only then.
 */

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include <assets/bvh.hpp>
#include <assets/texture_sampler.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace assets
{
    struct mesh_data;
    enum class vertex_format : uint8_t;
} // namespace assets

namespace rendering_engine
{
    struct material;
    struct mesh_proxy;

    /** @brief One triangle as the tracer reads it: its corners, the first's @c w its material's record. */
    struct path_tracing_triangle
    {
        std::array<float, 4> a{};
        std::array<float, 4> b{};
        std::array<float, 4> c{};
    };
    static_assert(sizeof(path_tracing_triangle) == 48, "a triangle mirrors the kernel's std430 record");

    /** @brief A triangle's three corners' texture coordinates: u and v of the first, the second and the third. */
    using path_tracing_triangle_uvs = std::array<float, 6>;

    /**
     * @brief What a hit on one triangle reads its maps through, as the
     *        kernel reads it: its corners' texture coordinates and the
     *        tangent and bitangent they span, in the space of its corners.
     *        A triangle with no texture coordinates, or with degenerate ones,
     *        has a zero tangent, which the kernel takes as none.
     */
    struct path_tracing_texcoord
    {
        /** @brief The first and the second corner's u and v. */
        std::array<float, 4> uv_ab{};
        /** @brief The third corner's u and v. */
        std::array<float, 4> uv_c{};
        /** @brief The direction u grows along, unnormalised. */
        std::array<float, 4> tangent{};
        /** @brief The direction v grows along, unnormalised. */
        std::array<float, 4> bitangent{};
    };
    static_assert(sizeof(path_tracing_texcoord) == 64, "a texture coordinate record mirrors the kernel's std430 one");

    /** @brief One node of the hierarchy as the tracer reads it (assets::bvh_node's layout). */
    struct path_tracing_node
    {
        std::array<float, 3> min{};
        uint32_t first{0};
        std::array<float, 3> max{};
        uint32_t count{0};
    };
    static_assert(sizeof(path_tracing_node) == 32, "a node mirrors the kernel's std430 record");

    /**
     * @brief A material as the tracer reads it, @c path_tracing_material of
     *        @c shaders/include/path_tracing_brdf.hlsli with the emission.
     */
    struct path_tracing_material_record
    {
        /** @brief The base colour and the metalness. */
        std::array<float, 4> base_color_metalness{1.0f, 1.0f, 1.0f, 0.0f};
        /** @brief The dielectric F0 and the perceptual roughness. */
        std::array<float, 4> dielectric_f0_roughness{0.04f, 0.04f, 0.04f, 0.5f};
        /** @brief The emitted radiance and the specular weight. */
        std::array<float, 4> emission_specular_weight{0.0f, 0.0f, 0.0f, 1.0f};
        /** @brief The sheen colour and its roughness. */
        std::array<float, 4> sheen_color_roughness{};
        /** @brief The clear coat, its roughness and the transmission. */
        std::array<float, 4> clearcoat_transmission{};
        /**
         * @brief Where the maps a hit samples are (the words a
         *        @ref path_tracing_map_resolver gives), a texture's and its
         *        sampling's for each @ref path_tracing_map in turn,
         *        then the bits of the maps that are bound
         *        (@ref path_tracing_map_bit), then one unused word.
         */
        std::array<uint32_t, 12> maps{};

        bool operator==(const path_tracing_material_record&) const = default;
    };
    static_assert(sizeof(path_tracing_material_record) == 128, "a material mirrors the kernel's std430 record");

    /** @brief The maps a hit samples, in the order of a record's @c maps. */
    enum class path_tracing_map : uint32_t
    {
        albedo,
        normal,
        /** @brief The metalness map, or the packed occlusion-roughness-metalness one (@ref path_tracing_map_orm). */
        metalness,
        roughness,
        emissive,
    };

    /** @brief The maps a record holds. */
    constexpr uint32_t path_tracing_map_count = 5;

    /** @brief The word of a record's @c maps that holds which maps are bound. */
    constexpr uint32_t path_tracing_map_flags = 2 * path_tracing_map_count;

    /** @brief The bit of the flags word that says @p map is bound. */
    constexpr uint32_t path_tracing_map_bit(path_tracing_map map) noexcept
    {
        return 1u << static_cast<uint32_t>(map);
    }

    /** @brief The bit of the flags word that says the metalness map is the packed one (green roughness, blue
     * metalness). */
    constexpr uint32_t path_tracing_map_orm = 1u << path_tracing_map_count;

    /** @brief The slot a @ref path_tracing_map_resolver gives a resource the tables do not hold. */
    constexpr uint32_t path_tracing_no_slot = ~uint32_t{0};

    /**
     * @brief Where the tracer finds a map: the slot of its texture and the
     *        word that says how it is sampled, @ref path_tracing_no_slot
     *        where there is none. Through the bindless tables they are the
     *        texture's slot and the slot of the sampler the map is read
     *        through (its own @p sampler where valid, else its texture's);
     *        through the map array (@c path_tracing_map_array) the layer its
     *        texture was resampled into and its @p sampling's wrap modes
     *        (@ref path_tracing_wrap_word).
     */
    struct path_tracing_map_resolver
    {
        std::function<uint32_t(gpu::texture, const assets::texture_sampler&)> texture;
        std::function<uint32_t(gpu::texture, gpu::sampler, const assets::texture_sampler&)> sampler;
    };

    /**
     * @brief The word the map array path samples a map by: its wrap along u
     *        in the low two bits and along v in the next two, each an
     *        @c assets::texture_wrap.
     */
    constexpr uint32_t path_tracing_wrap_word(const assets::texture_sampler& sampling) noexcept
    {
        return static_cast<uint32_t>(sampling.wrap_u) | (static_cast<uint32_t>(sampling.wrap_v) << 2u);
    }

    /**
     * @brief @p x wrapped into [0, 1] as @p wrap reads a coordinate outside
     *        it: the fractional part for a repeat, clamped for a clamp to the
     *        edge, and the fractional part of every other tile mirrored. The
     *        CPU twin of @c wrap_coordinate in @c shaders/passes/path_trace.hlsl.
     */
    ALPHA_API float path_tracing_wrap_coordinate(float x, assets::texture_wrap wrap) noexcept;

    /** @brief One placed mesh of the scene: its triangles in its own space, its placement and its material. */
    struct path_tracing_instance
    {
        const std::vector<assets::bvh_triangle>* triangles{nullptr};
        /** @brief The corners' texture coordinates, a record per triangle; null where the geometry has none. */
        const std::vector<path_tracing_triangle_uvs>* uvs{nullptr};
        /** @brief The geometry's identity (its mesh asset), which the signature holds. */
        const void* geometry{nullptr};
        core::math::mat4 world{1.0f};
        path_tracing_material_record material{};
    };

    /** @brief The scene the tracer uploads. */
    struct path_tracing_scene_data
    {
        std::vector<path_tracing_triangle> triangles;
        /** @brief Each triangle's texture coordinates and tangent frame, in the order of @c triangles. */
        std::vector<path_tracing_texcoord> texcoords;
        std::vector<path_tracing_node> nodes;
        std::vector<path_tracing_material_record> materials;
    };

    /**
     * @brief @p m as the tracer reads it: the standard material's factors
     *        (base colour, metalness, roughness, emission times its
     *        intensity, the dielectric's F0 from its index and specular
     *        colour, the specular factor, clear coat, sheen and
     *        transmission) and, with @p maps, where its bound albedo,
     *        normal, metalness (or packed), roughness and emissive maps
     *        lie in the bindless tables; or a grey diffuse surface for any
     *        other material or none. A map whose texture is still loading
     *        counts as unbound.
     */
    ALPHA_API path_tracing_material_record pack_path_tracing_material(const material* m,
                                                                      const path_tracing_map_resolver* maps = nullptr);

    /**
     * @brief The texture coordinates of the corners of @p mesh's full-level
     *        triangles, in the order and with the omissions of
     *        @c assets::full_level_triangles; empty where its @p format holds
     *        no texture coordinate.
     */
    ALPHA_API std::vector<path_tracing_triangle_uvs> path_tracing_triangle_uvs_of(const assets::mesh_data& mesh,
                                                                                  assets::vertex_format format);

    /**
     * @brief The tangent and bitangent the texture coordinates @p uv span
     *        over the triangle @p a, @p b, @p c: the directions u and v grow
     *        along in the triangle's plane, unnormalised; both zero where
     *        the coordinates are degenerate (they span no area). The kernel
     *        writes the same for the hardware scene.
     */
    ALPHA_API void path_tracing_tangent_frame(const core::math::vec3& a,
                                              const core::math::vec3& b,
                                              const core::math::vec3& c,
                                              const path_tracing_triangle_uvs& uv,
                                              core::math::vec3& tangent,
                                              core::math::vec3& bitangent) noexcept;

    /**
     * @brief The instance @p proxy adds to the scene, or false, leaving
     *        @p out, where it adds none: skinned or morphed
     *        (@p skinned_or_morphed counts those), one a ray of the hardware
     *        scene would not see whether it casts a shadow or not (hidden,
     *        drawn by the overlay, instanced or unplaced, or of geometry the
     *        hardware scene does not build), or, with @p needs_triangles, its
     *        geometry kept no triangles (a tracer that walks the hardware
     *        scene needs none).
     *        Its material is packed with @p maps (@ref pack_path_tracing_material).
     */
    ALPHA_API bool path_tracing_instance_of(const mesh_proxy& proxy,
                                            path_tracing_instance& out,
                                            uint32_t& skinned_or_morphed,
                                            bool needs_triangles = true,
                                            const path_tracing_map_resolver* maps = nullptr);

    /** @brief A hash of everything @p instances hold, which changes whenever the traced image would. */
    ALPHA_API uint64_t path_tracing_signature(std::span<const path_tracing_instance> instances) noexcept;

    /**
     * @brief The world-space triangles of @p instances in the order of their
     *        hierarchy with their texture coordinates and world-space
     *        tangent frames, the hierarchy, and one material record per
     *        distinct material, each triangle naming its own.
     */
    ALPHA_API path_tracing_scene_data build_path_tracing_scene(std::span<const path_tracing_instance> instances);
} // namespace rendering_engine
