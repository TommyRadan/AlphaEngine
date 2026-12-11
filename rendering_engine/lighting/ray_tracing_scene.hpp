// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ray_tracing_scene.hpp
 * @brief The scene as rays see it: a bottom-level acceleration structure per
 *        mesh geometry the world places, and a top-level structure over the
 *        placed meshes a ray sees, built on the GPU each frame ray-traced
 *        effects run (gpu/acceleration_structure.hpp): the shadow casters,
 *        and, made for the path tracer, the meshes that cast no shadow too.
 *
 * Each instance carries an instance mask (@ref ray_tracing_instance_mask):
 * a shadow caster both @ref ray_tracing_casters_mask and
 * @ref ray_tracing_every_mask, a mesh that casts no shadow, which the scene
 * places only when made for the path tracer's hardware traversal (its
 * @c shadowless), the second alone. The other effects trace the casters'
 * bit and meet the shadow casters alone; the path tracer traces the other
 * and meets every mesh.
 *
 * Made with surfaces, the scene also tells a ray what it hit: each
 * geometry's triangle normals, in object space, are computed on the GPU
 * from its vertex and index buffers the first frame a ray sees it
 * (@c passes/ray_tracing_normals.hlsl) into one buffer of normals, and each
 * frame the instances' records (@ref ray_tracing_surface: the normal
 * matrix, the diffuse albedo and the emission of the proxy's material, and
 * where its geometry's normals start) are written to a buffer a tracer
 * indexes by @c CommittedInstanceID(), with @c CommittedPrimitiveIndex()
 * on top of the record's first triangle.
 *
 * Which proxies a ray sees (@ref ray_traceable), when a geometry's
 * structure goes (@ref ray_tracing_geometry_stale) and an instance's record
 * (@ref pack_ray_tracing_surface) run without a device and are unit-tested.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/acceleration_structure.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine
{
    struct render_world;
    struct mesh_proxy;
    struct mesh_asset;
    struct material;

    /**
     * @brief Whether a ray sees @p proxy: a visible, placed, uninstanced
     *        scene mesh that casts a shadow (or, with @p shadowless, any
     *        such mesh), drawn from indexed triangle geometry whose records
     *        start with a position, neither skinned nor morphed (their
     *        vertex streams move on the GPU, which the structure built from
     *        the bind pose would not follow).
     */
    ALPHA_API bool ray_traceable(const mesh_proxy& proxy, bool shadowless = false);

    /**
     * @brief The instance mask of a shadow-casting instance, the one every
     *        ray-traced effect but the path tracer traces with
     *        (@c RAY_TRACING_CASTERS in @c shaders/include/ray_tracing_masks.hlsli).
     */
    constexpr uint8_t ray_tracing_casters_mask = 0x01;

    /**
     * @brief The instance mask every instance carries, which the path tracer
     *        traces with, so it sees the meshes that cast no shadow as well
     *        (@c RAY_TRACING_EVERY).
     */
    constexpr uint8_t ray_tracing_every_mask = 0x02;

    /**
     * @brief The instance mask @p proxy is placed under: both bits for a
     *        shadow caster, @ref ray_tracing_every_mask alone for a mesh that
     *        casts no shadow.
     */
    ALPHA_API uint8_t ray_tracing_instance_mask(const mesh_proxy& proxy) noexcept;

    /** @brief The frames a geometry's structure is kept after the last frame a ray saw it. */
    constexpr uint64_t ray_tracing_geometry_lifetime = 120;

    /**
     * @brief Whether a geometry's structure last used in frame @p last_used
     *        is released in frame @p frame.
     */
    constexpr bool ray_tracing_geometry_stale(uint64_t last_used, uint64_t frame) noexcept
    {
        return frame > last_used && frame - last_used > ray_tracing_geometry_lifetime;
    }

    /** @brief The fewest instances a top-level structure is made for. */
    constexpr uint32_t ray_tracing_min_instance_capacity = 64;

    /**
     * @brief The instance capacity a top-level structure is made with for
     *        @p instances instances: the next power of two, at least
     *        @ref ray_tracing_min_instance_capacity, so a scene that grows a
     *        little does not make a new structure every frame.
     */
    uint32_t ray_tracing_instance_capacity(uint32_t instances) noexcept;

    /**
     * @brief What a ray learns of the instance it hit, as the std430 record
     *        @c shaders/include/ray_tracing_surfaces.hlsli reads: the rows of
     *        the normal matrix (object to world, for normals), the diffuse
     *        albedo, the index of the geometry's first triangle normal, the
     *        emitted radiance and the specular reflectance
     *        (@ref pack_ray_tracing_reflectance).
     */
    struct ray_tracing_surface
    {
        std::array<float, 12> normal_rows{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        std::array<float, 3> albedo{};
        uint32_t first_triangle{0};
        std::array<float, 3> emission{};
        uint32_t reflectance{0};
    };
    static_assert(sizeof(ray_tracing_surface) == 80, "a surface mirrors the tracer's std430 record");

    /**
     * @brief The diffuse albedo and the emitted radiance a ray sees on a
     *        surface of @p mat: a standard material's base colour less its
     *        metalness and its emissive colour times its intensity; a mid
     *        grey that emits nothing for any other material, as the
     *        lightmap bake has it.
     */
    ALPHA_API void
    ray_tracing_surface_colors(const material* mat, core::math::vec3& albedo, core::math::vec3& emission) noexcept;

    /**
     * @brief A surface's specular reflectance in one word: @p f0, the
     *        reflectance at normal incidence, in the low three bytes as
     *        unorm8 red, green and blue, and its perceptual @p roughness in
     *        the high byte, each clamped to [0, 1].
     */
    ALPHA_API uint32_t pack_ray_tracing_reflectance(const core::math::vec3& f0, float roughness) noexcept;

    /**
     * @brief The specular reflectance a ray sees on a surface of @p mat
     *        (@ref pack_ray_tracing_reflectance): a standard material's
     *        dielectric 0.04 blended toward its base colour by its
     *        metalness, with its roughness; 0.04 at roughness 1 for any
     *        other material.
     */
    ALPHA_API uint32_t ray_tracing_surface_reflectance(const material* mat) noexcept;

    /**
     * @brief The record of an instance placed by @p normal_matrix (the
     *        inverse transpose of its world matrix) with the given colours,
     *        its geometry's normals from @p first_triangle, and its
     *        @p reflectance.
     */
    ALPHA_API ray_tracing_surface pack_ray_tracing_surface(const core::math::mat4& normal_matrix,
                                                           const core::math::vec3& albedo,
                                                           const core::math::vec3& emission,
                                                           uint32_t first_triangle,
                                                           uint32_t reflectance = 0) noexcept;

    /**
     * @brief The acceleration structures of a render world, owned by the
     *        renderer while a ray-traced effect runs.
     *
     * @ref update collects the world's @ref ray_traceable proxies, builds a
     * bottom-level structure for each geometry the first frame a ray sees it
     * (kept, with the geometry, until @ref ray_tracing_geometry_stale), and
     * builds the top-level structure over the proxies' placements, all at
     * the head of the frame's encoder, before any view's passes trace it.
     */
    class ray_tracing_scene
    {
    public:
        /**
         * @brief A scene on @p device; with @p surfaces it also keeps the
         *        triangle normals and the instances' surfaces (see the file's
         *        description), and with @p shadowless it also places the
         *        meshes that cast no shadow, masked so that only a ray traced
         *        with @ref ray_tracing_every_mask meets them; with
         *        @p texcoords it keeps beside the normals each triangle's
         *        texture coordinates and tangent frame (@ref texcoords).
         */
        explicit ray_tracing_scene(gpu::device& device,
                                   bool surfaces = false,
                                   bool shadowless = false,
                                   bool texcoords = false);
        ~ray_tracing_scene();

        ray_tracing_scene(const ray_tracing_scene&) = delete;
        ray_tracing_scene& operator=(const ray_tracing_scene&) = delete;

        /** @brief Records this frame's builds of @p world's structures on @p encoder. */
        void update(const render_world& world, gpu::command_encoder& encoder, uint64_t frame_index);

        /** @brief The top-level structure the last @ref update built, invalid before the first. */
        gpu::acceleration_structure top_level() const noexcept
        {
            return m_built ? m_top_level : gpu::acceleration_structure{};
        }

        /** @brief The instances the last @ref update put in the top-level structure. */
        uint32_t instance_count() const noexcept
        {
            return m_instance_count;
        }

        /**
         * @brief The key of each instance the last @ref update put in the
         *        top-level structure, in instance order (a ray's
         *        @c CommittedInstanceID): its proxy's handle, generation
         *        above index.
         */
        std::span<const uint64_t> instance_keys() const noexcept
        {
            return m_instance_keys;
        }

        /** @brief The geometries with a bottom-level structure. */
        size_t geometry_count() const noexcept
        {
            return m_geometries.size();
        }

        /** @brief Whether the scene keeps surfaces, and could make what it needs for them. */
        bool has_surfaces() const noexcept
        {
            return m_normal_pipeline.valid();
        }

        /**
         * @brief The instances' records, one per instance the last
         *        @ref update built, in instance order; invalid without
         *        surfaces or before the first.
         */
        gpu::buffer surfaces() const noexcept
        {
            return m_built ? m_surfaces : gpu::buffer{};
        }

        /** @brief The geometries' triangle normals, a float4 each; invalid without surfaces. */
        gpu::buffer normals() const noexcept
        {
            return m_built ? m_normals : gpu::buffer{};
        }

        /**
         * @brief The geometries' triangles' texture coordinates and object-space
         *        tangent frames, four float4s each at a triangle normal's index
         *        (@c rendering_engine::path_tracing_texcoord); invalid unless
         *        the scene was made with them.
         */
        gpu::buffer texcoords() const noexcept
        {
            return m_built ? m_texcoords : gpu::buffer{};
        }

        /**
         * @brief The material of each instance of the top level built last,
         *        by its instance ID (the order the instances were placed in),
         *        for a tracer that shades what its rays hit by more than the
         *        surfaces hold (the path tracer).
         */
        std::span<const material* const> instance_materials() const noexcept
        {
            return m_built ? std::span<const material* const>{m_instance_materials}
                           : std::span<const material* const>{};
        }

    private:
        struct geometry
        {
            // Kept alive while its structure is: the structure was built from
            // its buffers.
            std::shared_ptr<const mesh_asset> mesh;
            gpu::acceleration_structure structure{};
            uint64_t last_used{0};
            // Where its triangle normals start in the normals buffer.
            uint32_t first_triangle{0};
        };

        gpu::acceleration_structure bottom_level(const std::shared_ptr<const mesh_asset>& mesh,
                                                 gpu::command_encoder& encoder,
                                                 uint64_t frame_index,
                                                 uint32_t& first_triangle);
        void make_surface_pipeline();
        bool place_normals(geometry& entry, gpu::command_encoder& encoder);
        void record_normals(const geometry& entry, gpu::command_encoder& encoder);
        bool reserve_surfaces(uint32_t count);

        gpu::device* m_device{nullptr};
        bool m_shadowless{false};
        std::unordered_map<const mesh_asset*, geometry> m_geometries;
        std::vector<gpu::acceleration_structure_instance> m_instances;
        std::vector<uint64_t> m_instance_keys;
        std::vector<const material*> m_instance_materials;
        gpu::acceleration_structure m_top_level{};
        uint32_t m_capacity{0};
        uint32_t m_instance_count{0};
        bool m_built{false};

        // The surfaces: the normals kernel, the buffer of every geometry's
        // triangle normals (each geometry a run from its first triangle,
        // laid out again, every geometry's normals computed again, when it
        // is full) and the instances' records.
        gpu::shader_module m_normal_shader{};
        gpu::bind_group_layout m_normal_layout{};
        gpu::pipeline m_normal_pipeline{};
        gpu::buffer m_normals{};
        // Beside the normals, at the same index, where the scene keeps them.
        bool m_texcoords_on{false};
        gpu::buffer m_texcoords{};
        uint32_t m_normal_capacity{0};
        uint32_t m_normal_used{0};
        gpu::buffer m_surfaces{};
        uint32_t m_surface_capacity{0};
        std::vector<ray_tracing_surface> m_surface_records;
    };
} // namespace rendering_engine
