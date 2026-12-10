// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file eye_material.hpp
 * @brief The eye shading model: the material an eyeball is drawn with, the
 *        occlusion shell that darkens it under the lids, and the CPU twin
 *        of the refraction its fragment stage runs.
 *
 * @section eye_material_geometry The eyeball
 *
 * An eye instance draws one eyeball mesh, a sphere of
 * @ref eye_geometry::eyeball_radius about its node's origin in the mesh's
 * units, looking along the node's +X, the engine's forward axis (which
 * @c node::look_at turns toward its target). The iris is a disc across that
 * axis, its plane
 * @ref eye_geometry::iris_depth behind the sphere's front pole, its rim
 * @ref eye_geometry::iris_radius from the axis; the cornea is the cap of
 * the sphere over it, as far out from the axis as the iris. Any mesh
 * shaped so works, the engine's UV sphere among them
 * (assets::generate_sphere); its texture coordinates are not read.
 *
 * @section eye_material_shading The shading
 *
 * The template (@ref eye_material_template) runs the standard material's
 * vertex stage and lighting (@c shaders/include/lit_vertex.hlsli,
 * @c lit_shading.hlsli) with @c shaders/materials/eye.hlsl as its stages.
 * Its vertex stage hands the fragment stage the node's frame
 * (@c AE_OBJECT_FRAME), in which the fragment stage works out, for each
 * point of the cornea, where the view ray, bent by the cornea's index of
 * refraction (@ref eye_geometry::ior), meets the iris plane
 * (@ref eye_refracted_iris_point on the CPU), so the iris lies behind the
 * cornea and shifts as the view moves. The point on the iris there gives
 * its colour: the pupil, @ref eye_look::pupil_size of the iris's radius,
 * black, the rest the iris colour times the iris map (@c iris_map, its
 * pupil @ref eye_look::iris_map_pupil of its radius, scaled to the pupil
 * size), darkened toward the rim by the limbal ring. The iris is lit
 * through its own normal, a bowl that sinks toward the pupil
 * (@ref eye_look::iris_concavity), with no specular of its own; the
 * sclera, the rest of the eyeball, by its colour times the sclera map
 * (@c sclera_map, read by the eyeball's direction from its centre,
 * longitude and latitude about the eye's axis), through the scattering
 * profile of @ref eye_look::scatter_color and
 * @ref eye_look::scatter_radius (the screen-space diffusion's where it
 * runs, else the pre-integrated spread), and over all of it a clear coat
 * on the eyeball's own normal, the sharp, wet lobe of the tear film
 * (@ref eye_look::cornea_roughness, @ref eye_look::wetness).
 *
 * Everything it needs is in every backend: no ray query, mesh stage,
 * 64-bit atomic or bindless table, so it draws the same on Vulkan,
 * Direct3D 12, Metal and WebGPU. With the subsurface pass off the sclera
 * is lit by the pre-integrated spread alone.
 *
 * @section eye_material_occlusion The occlusion shell
 *
 * @ref eye_occlusion_material_template draws a shell over the eye, a mesh a
 * little larger than the eyeball that the lids' opening shapes, as a
 * multiply over what lies behind it: it darkens the eye toward the top and
 * the bottom of the shell's texture coordinates, under the lids, and
 * toward its left and right edges, the corners, by
 * @ref eye_occlusion_look, or by its @c occlusion_map's red channel where
 * one is bound. It writes no depth and casts no shadow.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include <assets/material_graph.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>

namespace rendering_engine
{
    struct material_library;

    /** @brief The names the eye templates are registered under and declare their parameters and slots by. */
    namespace eye_material_names
    {
        /** @brief The eye template's name in the material library. */
        inline constexpr std::string_view template_name = "eye";

        /** @brief The occlusion shell's template name in the material library. */
        inline constexpr std::string_view occlusion_template_name = "eye_occlusion";

        /**
         * @brief The eyeball's geometry (@c float4): the eyeball's radius in
         *        @c x, the iris's radius in @c y and its depth in @c z, in the
         *        mesh's units, and the cornea's index of refraction in @c w.
         */
        inline constexpr std::string_view shape = assets::material_graph_eye::shape;

        /** @brief The iris (@c float4): its linear colour in @c rgb and the pupil's size in @c a. */
        inline constexpr std::string_view iris = assets::material_graph_eye::iris;

        /**
         * @brief The iris's detail (@c float4): its concavity in @c x, the
         *        limbal ring's width in @c y and darkness in @c z, and the
         *        share of its radius the iris map's pupil covers in @c w.
         */
        inline constexpr std::string_view iris_detail = assets::material_graph_eye::iris_detail;

        /** @brief The sclera (@c float4): its linear colour in @c rgb and its roughness in @c a. */
        inline constexpr std::string_view sclera = assets::material_graph_eye::sclera;

        /**
         * @brief The sclera's scattering (@c float4): the distance each
         *        channel scatters, a share of the radius, in @c rgb and the
         *        radius, in world units, in @c a.
         */
        inline constexpr std::string_view scatter = assets::material_graph_eye::scatter;

        /**
         * @brief The tear film (@c float4): the cornea's roughness in @c x,
         *        the wetness in @c y and the number of the sclera's
         *        scattering profile (subsurface_profiles.hpp) in @c z.
         */
        inline constexpr std::string_view cornea = assets::material_graph_eye::cornea;

        /** @brief The iris map's slot: the iris's colour, sRGB, its pupil at the centre. */
        inline constexpr std::string_view iris_map = "iris_map";

        /** @brief The sclera map's slot: the sclera's colour, sRGB, by longitude and latitude about the eye's axis. */
        inline constexpr std::string_view sclera_map = "sclera_map";

        /** @brief The keyword set while an iris map is bound. */
        inline constexpr std::string_view iris_map_keyword = "IRIS_MAP";

        /** @brief The keyword set while a sclera map is bound. */
        inline constexpr std::string_view sclera_map_keyword = "SCLERA_MAP";

        /**
         * @brief The occlusion shell's look (@c float4): its strength in @c x,
         *        the share of the shell's height the lids' shadow reaches
         *        over in @c y, the share of its width the corners' reaches
         *        over in @c z, and how sharply both fall off in @c w.
         */
        inline constexpr std::string_view occlusion = "occlusion";

        /** @brief The occlusion shell's map slot: the occlusion, 0 to 1, in its red channel. */
        inline constexpr std::string_view occlusion_map = "occlusion_map";

        /** @brief The keyword set while an occlusion map is bound. */
        inline constexpr std::string_view occlusion_map_keyword = "OCCLUSION_MAP";
    } // namespace eye_material_names

    /** @brief The eyeball's shape, in the mesh's units (see the file comment). */
    struct eye_geometry
    {
        /** @brief The eyeball's radius. */
        float eyeball_radius{0.5f};

        /** @brief The iris's radius, from the eye's axis to the limbus. */
        float iris_radius{0.25f};

        /** @brief How far behind the cornea's front pole the iris plane lies. */
        float iris_depth{0.1f};

        /** @brief The cornea's index of refraction against air. */
        float ior{1.376f};

        friend bool operator==(const eye_geometry&, const eye_geometry&) = default;
    };

    /** @brief How an eye looks; what @ref set_eye_look writes to an eye instance. */
    struct eye_look
    {
        eye_geometry geometry{};

        /** @brief The linear colour of the iris, which the iris map multiplies. */
        core::math::vec3 iris_color{0.18f, 0.32f, 0.45f};

        /** @brief The pupil's radius, a share of the iris's, 0 to 1. */
        float pupil_size{0.35f};

        /** @brief How deep the iris's bowl sinks toward the pupil, tilting its normal; 0 for a flat iris. */
        float iris_concavity{0.6f};

        /** @brief The limbal ring's width, a share of the iris's radius. */
        float limbus_width{0.12f};

        /** @brief How dark the limbal ring is at its middle, 0 to 1. */
        float limbus_darkness{0.75f};

        /** @brief The share of the iris map's radius its pupil covers, which the pupil size rescales. */
        float iris_map_pupil{0.3f};

        /** @brief The linear colour of the sclera, which the sclera map multiplies. */
        core::math::vec3 sclera_color{0.82f, 0.78f, 0.74f};

        /** @brief The sclera's perceptual roughness, under the tear film. */
        float sclera_roughness{0.45f};

        /** @brief The distance each channel scatters under the sclera, a share of @ref scatter_radius. */
        core::math::vec3 scatter_color{1.0f, 0.45f, 0.35f};

        /** @brief How far light scatters under the sclera, in world units; 0 for none. */
        float scatter_radius{0.004f};

        /** @brief The tear film's perceptual roughness, the sharpness of the wet highlight. */
        float cornea_roughness{0.06f};

        /** @brief How much of the tear film covers the eye, 0 to 1. */
        float wetness{1.0f};

        friend bool operator==(const eye_look&, const eye_look&) = default;
    };

    /** @brief How the occlusion shell darkens the eye; what @ref set_eye_occlusion_look writes. */
    struct eye_occlusion_look
    {
        /** @brief How much light the shell takes away where it is darkest, 0 to 1. */
        float strength{0.6f};

        /** @brief The share of the shell's height, from its top and its bottom, the lids' shadow reaches over. */
        float lid_extent{0.35f};

        /** @brief The share of the shell's width, from either side, the corners' shadow reaches over. */
        float corner_extent{0.25f};

        /** @brief How sharply the shadows fall off toward the open eye; 1 for linearly. */
        float falloff{2.0f};

        friend bool operator==(const eye_occlusion_look&, const eye_occlusion_look&) = default;
    };

    /** @brief The number of parameters @ref eye_parameter_values packs. */
    inline constexpr uint32_t eye_parameter_count = 6;

    /**
     * @brief The eye template's parameters @p look packs into, by name: each
     *        value clamped to what the shader can draw (a radius above 0, an
     *        iris inside the eyeball, an index of refraction of at least 1,
     *        a share 0 to 1). The cornea's profile number is @p profile.
     */
    ALPHA_API std::array<std::pair<std::string_view, core::math::vec4>, eye_parameter_count>
    eye_parameter_values(const eye_look& look, uint32_t profile = 0);

    /** @brief The occlusion shell's parameter @p look packs into, clamped as @ref eye_parameter_values clamps. */
    ALPHA_API core::math::vec4 eye_occlusion_parameter_value(const eye_occlusion_look& look);

    /** @brief The height of the iris plane on the eye's axis, from the eyeball's centre. */
    ALPHA_API float eye_iris_plane(const eye_geometry& geometry);

    /**
     * @brief Where the view ray from @p view_origin through the point
     *        @p surface_point of the cornea meets the iris plane once the
     *        cornea has bent it, both in the eye's space (the mesh's, its
     *        axis +X); the CPU twin of what @c shaders/materials/eye.hlsl
     *        works out per fragment.
     *
     * The ray refracts at the eyeball's normal there into a medium of
     * @ref eye_geometry::ior. Empty when the point faces away from the view,
     * or the bent ray does not head back toward the iris plane.
     */
    ALPHA_API std::optional<core::math::vec3> eye_refracted_iris_point(const eye_geometry& geometry,
                                                                       const core::math::vec3& surface_point,
                                                                       const core::math::vec3& view_origin);

    /**
     * @brief The point where the ray from @p origin along @p direction first
     *        meets the eyeball's sphere, in the eye's space; empty when it
     *        misses.
     */
    ALPHA_API std::optional<core::math::vec3>
    eye_surface_point(const eye_geometry& geometry, const core::math::vec3& origin, const core::math::vec3& direction);

    /**
     * @brief The point of the cornea where the point of the iris plane at
     *        @p iris_point (its Y and Z in the eye's space) appears to a view
     *        from @p view_origin: the surface point
     *        whose bent view ray (@ref eye_refracted_iris_point) meets the
     *        plane there, found by Newton's method from where the straight
     *        line meets the sphere. Empty when it does not converge, as for
     *        an iris point hidden at a grazing view.
     */
    ALPHA_API std::optional<core::math::vec3> eye_apparent_iris_point(const eye_geometry& geometry,
                                                                      const core::math::vec2& iris_point,
                                                                      const core::math::vec3& view_origin);

    /**
     * @brief An instance of the eye template: a @ref material that holds the
     *        sclera's scattering profile in standard_subsurface_profiles()
     *        while it lives, so the screen-space diffusion blurs it.
     */
    class ALPHA_API eye_material : public material
    {
    public:
        explicit eye_material(const std::shared_ptr<material_template>& tmpl);
        ~eye_material() override;

        eye_material(const eye_material&) = delete;
        eye_material& operator=(const eye_material&) = delete;

        /** @brief Writes @p look's parameters, holding the profile of its scattering. */
        void set_look(const eye_look& look);

        /** @brief The look last written, the template's defaults before any. */
        const eye_look& look() const noexcept;

        /** @brief The number of the sclera's scattering profile, 0 for none. */
        uint32_t subsurface_profile() const noexcept;

    private:
        eye_look m_look{};
        uint32_t m_subsurface_profile{0};
    };

    /**
     * @brief The eye template's descriptor, drawn in the pass whose
     *        per-frame layout is @p frame_layout (see the file comment).
     *        Device-free, so a test can validate it.
     */
    ALPHA_API material_template_descriptor eye_material_template(gpu::bind_group_layout frame_layout);

    /**
     * @brief The eye template @p library holds, registered from
     *        @ref eye_material_template the first time an eye asks for it,
     *        so a game without eyes compiles none of its shaders; null, with
     *        the reason logged, when it cannot be registered.
     */
    ALPHA_API std::shared_ptr<material_template> eye_material_template(material_library& library);

    /** @brief The occlusion shell's template descriptor (see the file comment). Device-free. */
    ALPHA_API material_template_descriptor eye_occlusion_material_template(gpu::bind_group_layout frame_layout);

    /** @brief The occlusion shell's template @p library holds, registered the first time, as @ref
     * eye_material_template. */
    ALPHA_API std::shared_ptr<material_template> eye_occlusion_material_template(material_library& library);

    /**
     * @brief The names of @ref eye_look's settings, as a scene file's @c "eye"
     *        material and a script name them: @c eyeball_radius,
     *        @c iris_radius, @c iris_depth, @c ior, @c iris_color,
     *        @c pupil_size, @c iris_concavity, @c limbus_width,
     *        @c limbus_darkness, @c iris_map_pupil, @c sclera_color,
     *        @c sclera_roughness, @c scatter_color, @c scatter_radius,
     *        @c cornea_roughness and @c wetness.
     */
    ALPHA_API std::span<const std::string_view> eye_look_setting_names();

    /**
     * @brief The width of the setting @p name of an @ref eye_look: 1 for a
     *        number, 3 for a colour; 0 for a name that is none.
     */
    ALPHA_API uint32_t eye_look_setting_width(std::string_view name);

    /**
     * @brief Writes @p value, in its leading components, to the setting
     *        @p name of @p look; false, leaving it, for a name that is none.
     */
    ALPHA_API bool set_eye_look_setting(eye_look& look, std::string_view name, const core::math::vec4& value);

    /** @brief The setting @p name of @p look in its leading components; empty for a name that is none. */
    ALPHA_API std::optional<core::math::vec4> eye_look_setting(const eye_look& look, std::string_view name);

    /** @brief Writes @p look to the eye instance @p mat: through @ref eye_material::set_look where it is one. */
    ALPHA_API void set_eye_look(material& mat, const eye_look& look);

    /** @brief Writes @p look to the occlusion shell instance @p mat. */
    ALPHA_API void set_eye_occlusion_look(material& mat, const eye_occlusion_look& look);
} // namespace rendering_engine
