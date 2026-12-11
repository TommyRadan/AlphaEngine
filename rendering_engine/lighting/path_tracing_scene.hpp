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
 * material is read as the standard material's factors
 * (@ref pack_path_tracing_material: its maps are not sampled), any other
 * material as a grey diffuse surface. The scene's signature changes with
 * anything the image depends on, so the tracer restarts its accumulation
 * and builds the scene again only then.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <assets/bvh.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>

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

        bool operator==(const path_tracing_material_record&) const = default;
    };
    static_assert(sizeof(path_tracing_material_record) == 80, "a material mirrors the kernel's std430 record");

    /** @brief One placed mesh of the scene: its triangles in its own space, its placement and its material. */
    struct path_tracing_instance
    {
        const std::vector<assets::bvh_triangle>* triangles{nullptr};
        /** @brief The geometry's identity (its mesh asset), which the signature holds. */
        const void* geometry{nullptr};
        core::math::mat4 world{1.0f};
        path_tracing_material_record material{};
    };

    /** @brief The scene the tracer uploads. */
    struct path_tracing_scene_data
    {
        std::vector<path_tracing_triangle> triangles;
        std::vector<path_tracing_node> nodes;
        std::vector<path_tracing_material_record> materials;
    };

    /**
     * @brief @p m as the tracer reads it: the standard material's factors
     *        (base colour, metalness, roughness, emission times its
     *        intensity, the dielectric's F0 from its index and specular
     *        colour, the specular factor, clear coat, sheen and
     *        transmission), or a grey diffuse surface for any other
     *        material or none.
     */
    ALPHA_API path_tracing_material_record pack_path_tracing_material(const material* m);

    /**
     * @brief The instance @p proxy adds to the scene, or false, leaving
     *        @p out, where it adds none: skinned or morphed
     *        (@p skinned_or_morphed counts those), one a ray of the hardware
     *        scene would not see whether it casts a shadow or not (hidden,
     *        drawn by the overlay, instanced or unplaced, or of geometry the
     *        hardware scene does not build), or, with @p needs_triangles, its
     *        geometry kept no triangles (a tracer that walks the hardware
     *        scene needs none).
     */
    ALPHA_API bool path_tracing_instance_of(const mesh_proxy& proxy,
                                            path_tracing_instance& out,
                                            uint32_t& skinned_or_morphed,
                                            bool needs_triangles = true);

    /** @brief A hash of everything @p instances hold, which changes whenever the traced image would. */
    ALPHA_API uint64_t path_tracing_signature(std::span<const path_tracing_instance> instances) noexcept;

    /**
     * @brief The world-space triangles of @p instances in the order of their
     *        hierarchy, the hierarchy, and one material record per distinct
     *        material, each triangle naming its own.
     */
    ALPHA_API path_tracing_scene_data build_path_tracing_scene(std::span<const path_tracing_instance> instances);
} // namespace rendering_engine
