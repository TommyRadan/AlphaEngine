// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/texture_sampler.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>

namespace rendering_engine
{
    struct environment_probe;
    struct texture_asset;

    // Built-in physically-based lit 3D scene material
    // (metallic-roughness workflow). Cook-
    // Torrance specular (GGX distribution, Smith geometry, Schlick-
    // Fresnel) plus a Lambertian diffuse, driven by the per-frame lights
    // UBO the @ref scene_pass uploads at slot 0, binding 2. The modern
    // default surface: more expensive than @ref phong_material but the
    // single biggest step toward physically based visual fidelity.
    //
    // One instance of the shared standard @ref material_template (built
    // by @ref create_template; the renderer keeps one and hands every
    // instance the same). Which maps the shaders sample is a compile-
    // time keyword set derived from the maps that are bound (see
    // @ref material_keyword), so an instance with no normal map draws a
    // variant with no normal-map code, and every instance with the same
    // keywords and base params shares one pipeline.
    //
    // Consumes the position+uv+normal+tangent vertex stream (the tangent
    // feeds the normal-map TBN basis); @ref set_tangents(false) switches
    // to a tangent-less position+uv+normal record and @ref set_skinned
    // to the skinned position+uv+normal+tangent+skin record. Slot layout
    // matches the other 3D materials: the per-frame group at slot 0
    // (camera + lights, owned by the @ref scene_pass) and the per-draw
    // group at slot 1 (model + normal matrix, built by each renderable,
    // plus the joint palette when skinned). The PBR
    // scalars and the optional maps live in the per-material group at
    // slot 2 owned by each instance.
    //
    // Ambient comes from image-based lighting when an @ref environment is
    // attached (diffuse irradiance + prefiltered specular weighted by the
    // split-sum BRDF LUT); otherwise it falls back to the flat
    // @c ambient * albedo term driven by the per-frame ambient light.
    struct ALPHA_API standard_material : public material
    {
        // @p tmpl is the shared standard template (see @ref create_template).
        explicit standard_material(std::shared_ptr<material_template> tmpl);
        ~standard_material() override;

        // The template every standard_material shares. @p frame_layout is
        // the per-frame bind-group layout owned by the @ref scene_pass; it
        // must match the layout the pass binds at slot 0 every frame so
        // the pipelines and the runtime bind group agree on slot shape.
        static std::shared_ptr<material_template> create_template(gpu::device& device,
                                                                  gpu::bind_group_layout frame_layout);

        // The descriptor @ref create_template builds from, exposed as a
        // separate, device-free step: it touches no gpu::device.
        static material_template_descriptor template_descriptor(gpu::bind_group_layout frame_layout);

        // Base (albedo) colour. When an albedo map is set the sampled
        // texel modulates this tint (white leaves it unchanged). The
        // alpha channel, times @ref material_params::opacity, is the
        // output alpha.
        void set_base_color(const assets::color& color);

        // Metalness in [0, 1]. 0 is a dielectric (plastic, wood), 1 is a
        // raw metal whose diffuse term vanishes and whose specular tints
        // toward the base colour.
        void set_metalness(float metalness);

        // Perceptual roughness in [0, 1]. 0 is a mirror-smooth surface,
        // 1 is fully diffuse.
        void set_roughness(float roughness);

        // Emissive colour added after shading (unaffected by lights).
        // Black (the default) emits nothing.
        void set_emissive(const assets::color& color);

        // Scalar multiplier on the emissive colour.
        void set_emissive_intensity(float intensity);

        /** @brief The base colour (@ref set_base_color). */
        const assets::color& base_color() const noexcept
        {
            return m_base_color;
        }

        /** @brief The emissive colour (@ref set_emissive) and its multiplier (@ref set_emissive_intensity). */
        const assets::color& emissive() const noexcept
        {
            return m_emissive;
        }
        float emissive_intensity() const noexcept
        {
            return m_emissive_intensity;
        }

        /** @brief The metalness (@ref set_metalness). */
        float metalness() const noexcept
        {
            return m_metalness;
        }

        /** @brief The perceptual roughness (@ref set_roughness). */
        float roughness() const noexcept
        {
            return m_roughness;
        }

        // The scalar surface values, as the setters of each set them.
        struct surface_values
        {
            assets::color base_color{255, 255, 255, 255};
            float metalness{0.0f};
            float roughness{1.0f};
            assets::color emissive{0, 0, 0, 255};
            float emissive_intensity{1.0f};
            float occlusion_strength{1.0f};
            float ibl_intensity{1.0f};
            float ior{1.5f};
            float specular_factor{1.0f};
            core::math::vec3 specular_color{1.0f, 1.0f, 1.0f};
            float clearcoat_factor{0.0f};
            float clearcoat_roughness{0.0f};
            core::math::vec3 sheen_color{0.0f, 0.0f, 0.0f};
            float sheen_roughness{0.0f};
            float anisotropy_strength{0.0f};
            float anisotropy_rotation{0.0f};
            core::math::vec3 subsurface_color{0.0f, 0.0f, 0.0f};
            float subsurface_radius{0.0f};
            float transmission_factor{0.0f};
            float thickness{0.0f};
            float attenuation_distance{std::numeric_limits<float>::infinity()};
            core::math::vec3 attenuation_color{1.0f, 1.0f, 1.0f};
            float diffuse_transmission_factor{0.0f};
            core::math::vec3 diffuse_transmission_color{1.0f, 1.0f, 1.0f};
        };

        // Sets every scalar surface value at once, in one upload of the
        // per-material block, where each setter uploads it again; each value
        // is held to the range its setter holds it to.
        void set_surface(const surface_values& values);

        // Each set_*_map takes the colour space the image was authored
        // in and uploads the matching RGBA8 format (@ref rgba8_format):
        // colour maps default to sRGB so the sampler decodes them to
        // linear before the PBR math, data maps default to linear so their
        // bytes are read as-is. Override only when an asset breaks the
        // convention (e.g. an albedo exported already-linear). Binding or
        // clearing a map changes the keyword set, so the instance rebinds
        // to the matching pipeline variant.
        //
        // Each map can instead be a shared @ref texture_asset from the
        // asset cache (the overloads taking a @c shared_ptr): the instance
        // samples the asset's own upload — in whatever format and colour
        // space it was loaded — rather than a private copy, holds a
        // reference to it, and follows it when its texture is replaced (an
        // asynchronous load resolving, a debug hot reload; see
        // @ref refresh_texture_assets). A null asset clears the map.
        //
        // A shared map can also be given the sampling it is read with (the
        // overloads taking an @c assets::texture_sampler). The default reads
        // it through its texture's own sampler, which for a texture of the
        // asset cache is that same default: repeat, trilinear, at the
        // device's texture anisotropy and level-of-detail bias. Any other
        // reads it through a sampler of the instance's, built from it by
        // @ref map_sampler_descriptor and bound beside the texture. Binding
        // the map again without one, or clearing it, goes back to the
        // default.

        // Bind an albedo (base-colour) texture; its rgb multiplies the
        // base colour and its alpha the output alpha. Replaces any
        // previous map and rebuilds the per-material bind group. Colour
        // data: sRGB by default.
        void set_albedo_map(const assets::image& image, assets::color_space space = assets::color_space::srgb);
        void set_albedo_map(std::shared_ptr<texture_asset> texture);
        void set_albedo_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_albedo_map();

        // Bind a tangent-space normal map; perturbs the shading normal
        // through the per-vertex TBN basis. Sampled only while
        // @ref set_tangents is on (the default). Vector data: linear by
        // default (an sRGB decode would bend the normals).
        void set_normal_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_normal_map(std::shared_ptr<texture_asset> texture);
        void set_normal_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_normal_map();

        // Bind a metalness map; its red channel multiplies the metalness
        // scalar. Scalar data: linear by default. Ignored while an ORM
        // map is bound.
        void set_metalness_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_metalness_map(std::shared_ptr<texture_asset> texture);
        void set_metalness_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_metalness_map();

        // Bind a roughness map; its red channel multiplies the roughness
        // scalar. Scalar data: linear by default. Ignored while an ORM
        // map is bound.
        void set_roughness_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_roughness_map(std::shared_ptr<texture_asset> texture);
        void set_roughness_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_roughness_map();

        // Bind an ambient-occlusion map; its red channel scales the
        // ambient (indirect) term, weighted by @ref set_occlusion_strength.
        // Scalar data: linear by default. Overrides the packed ORM map's
        // R channel while both are bound.
        void set_occlusion_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_occlusion_map(std::shared_ptr<texture_asset> texture);
        void set_occlusion_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_occlusion_map();

        // Bind one packed occlusion / roughness / metallic map — R
        // occlusion, G roughness, B metallic, the glTF convention — in
        // place of the metalness and roughness maps, which stay bound but
        // unused until it is cleared. Its R channel is the occlusion
        // source unless a separate occlusion map is bound; a packed map
        // whose R carries no occlusion is muted with
        // @ref set_occlusion_strength(0). Data: linear by default.
        void set_orm_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_orm_map(std::shared_ptr<texture_asset> texture);
        void set_orm_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_orm_map();

        // How much the occlusion source (the separate map, else the packed
        // map's R) darkens the ambient term: 0 ignores it, 1 (the default)
        // applies it fully.
        void set_occlusion_strength(float strength);

        // The dielectric specular (KHR_materials_ior, KHR_materials_specular):
        // the index of refraction of the surface's dielectric part (1.5 by
        // default, a reflectance of 0.04 at normal incidence; held at 1 or
        // more), the linear colour that tints that reflectance (white by
        // default; components above 1 brighten it, the result held at 1),
        // and the factor that scales the dielectric specular as a whole, 0
        // to 1 (1 by default). A metal's reflection takes none of them.
        void set_ior(float ior);
        float ior() const noexcept;
        // The reflectance at normal incidence of a dielectric of index @p ior
        // against air, ((ior - 1) / (ior + 1))^2, worked out in double so an
        // index of 1.5 gives exactly 0.04f.
        static float dielectric_f0(float ior) noexcept;
        void set_specular_factor(float factor);
        float specular_factor() const noexcept;
        void set_specular_color(const core::math::vec3& color);
        const core::math::vec3& specular_color() const noexcept;

        // The clear coat (KHR_materials_clearcoat): a dielectric layer of
        // index 1.5 over the whole surface, with a specular lobe of its own
        // on the surface's interpolated normal. The factor says how much of
        // it there is, 0 (none, the default) to 1; the surface below loses
        // the light the layer reflects. Its perceptual roughness runs from
        // 0 (the default, a mirror finish) to 1. A factor above 0 draws the
        // material through the clear coat's variant.
        void set_clearcoat_factor(float factor);
        float clearcoat_factor() const noexcept;
        void set_clearcoat_roughness(float roughness);
        float clearcoat_roughness() const noexcept;

        // The sheen (KHR_materials_sheen), for cloth: a lobe that scatters
        // light back at grazing angles over the surface below it, which
        // loses the light the sheen reflects. Its colour, linear, each
        // component 0 to 1, says how much of each primary the sheen
        // reflects, black (the default) none; its perceptual roughness
        // runs from 0 (the default, a sheen close to the surface's
        // silhouette) to 1. A colour above black draws the material
        // through the sheen's variant.
        void set_sheen_color(const core::math::vec3& color);
        const core::math::vec3& sheen_color() const noexcept;
        void set_sheen_roughness(float roughness);
        float sheen_roughness() const noexcept;

        // The anisotropy (KHR_materials_anisotropy), for brushed metal, hair
        // and vinyl: the specular lobe stretched along a direction in the
        // tangent plane. Its strength, 0 (the default, an isotropic lobe) to
        // 1, says how far the highlight stretches; its rotation, in radians
        // counter-clockwise from the tangent (0 by default), turns the
        // direction. A strength above 0 draws the material through the
        // anisotropy's variant, which needs the tangent frame
        // (@ref set_tangents): without it the lobe stays isotropic.
        void set_anisotropy_strength(float strength);
        float anisotropy_strength() const noexcept;
        void set_anisotropy_rotation(float radians);
        float anisotropy_rotation() const noexcept;

        // The scattering profile, for skin, wax, marble and leaves: light
        // entering the surface leaves it again some way off, which softens
        // its lighting and colours its shadows' edges. The radius, in world
        // units (0, the default, for none), is how far the light travels
        // under the surface; the colour, each component 0 to 1, how far
        // each channel travels as a fraction of it (skin's red farthest).
        // A radius and a colour above 0 draw the material through the
        // scattering variant, which pre-integrates each light's diffuse
        // term over the surface's curvature
        // (shaders/include/subsurface.hlsli).
        void set_subsurface_color(const core::math::vec3& color);
        const core::math::vec3& subsurface_color() const noexcept;
        void set_subsurface_radius(float radius);
        float subsurface_radius() const noexcept;

        // The number of the profile among standard_subsurface_profiles()
        // (subsurface_profiles.hpp), which the screen-space diffusion reads
        // the profile by; 0 without one, or when the table is full, which
        // leaves the material to its pre-integrated scattering.
        uint32_t subsurface_profile() const noexcept;

        // Bind the anisotropy's map (data: linear by default), read only
        // while the anisotropy strength is above 0: its RG, from [0, 1] to
        // [-1, 1], give the direction in the tangent frame, which the
        // rotation turns, and its B scales the strength. It is a glTF
        // extension map, sharing the extension maps' sampler (see
        // @ref set_specular_map), after the sheen roughness map in its
        // order.
        void set_anisotropy_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_anisotropy_map(std::shared_ptr<texture_asset> texture);
        void set_anisotropy_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_anisotropy_map();

        // Bind the sheen's maps, read only while the sheen colour is above
        // black: the sheen colour map's RGB scales the colour (colour:
        // sRGB by default), the sheen roughness map's A the roughness
        // (data: linear by default). They are glTF extension maps, sharing
        // the extension maps' sampler (see @ref set_specular_map), after
        // the clear coat normal map in its order.
        void set_sheen_color_map(const assets::image& image, assets::color_space space = assets::color_space::srgb);
        void set_sheen_color_map(std::shared_ptr<texture_asset> texture);
        void set_sheen_color_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_sheen_color_map();
        void set_sheen_roughness_map(const assets::image& image,
                                     assets::color_space space = assets::color_space::linear);
        void set_sheen_roughness_map(std::shared_ptr<texture_asset> texture);
        void set_sheen_roughness_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_sheen_roughness_map();

        // The transmission (KHR_materials_transmission): how much of the
        // light its dielectric part does not reflect passes through the
        // surface, 0 (none, the default) to 1, refracting the opaque scene
        // behind it (the copy the scene pass makes of it), blurred by its
        // roughness and tinted by its base colour, and letting the
        // directional, point and spot lights behind it through. A metal
        // lets nothing through. A factor above 0 draws the material through
        // the transmission's variant, after the opaque queue (see
        // @ref material::reads_scene_color); a transparent material draws
        // it in the transparent queue, refracting the same copy, which holds
        // the opaque queue alone, and blends the result over what lies
        // behind it by its alpha.
        void set_transmission_factor(float factor);
        float transmission_factor() const noexcept;

        // The volume under a transmissive surface (KHR_materials_volume):
        // its thickness in the mesh's units (scaled by the draw's model
        // matrix), 0 (the default) for a thin wall that bends no light, and
        // the colour white light turns after crossing the attenuation
        // distance of it (linear, each component 0 to 1, white by default)
        // through the medium. An attenuation distance of 0 or less, or
        // infinite (the default), attenuates nothing. A thickness above 0
        // draws a transmissive material through the volume's variant.
        void set_thickness(float thickness);
        float thickness() const noexcept;
        void set_attenuation_distance(float distance);
        float attenuation_distance() const noexcept;
        void set_attenuation_color(const core::math::vec3& color);
        const core::math::vec3& attenuation_color() const noexcept;

        // The diffuse transmission (KHR_materials_diffuse_transmission), for
        // thin surfaces lit from behind (leaves, paper): how much of the
        // light its dielectric part neither reflects nor transmits passes
        // through it diffusely, 0 (none, the default) to 1, and the colour of
        // that light (linear, each component 0 to 1, white by default). The
        // surface below loses what passes. A factor above 0 draws the
        // material through the diffuse transmission's variant; it reads no
        // scene colour and stays in the opaque queue.
        void set_diffuse_transmission_factor(float factor);
        float diffuse_transmission_factor() const noexcept;
        void set_diffuse_transmission_color(const core::math::vec3& color);
        const core::math::vec3& diffuse_transmission_color() const noexcept;

        // Bind the maps of the transmission, the volume and the diffuse
        // transmission, each read only in its lobe's variant: the
        // transmission map's R scales the transmission factor, the thickness
        // map's G the thickness (data: linear by default), the diffuse
        // transmission map's A the diffuse transmission factor (data: linear
        // by default) and the diffuse transmission colour map's RGB its
        // colour (colour: sRGB by default). They are glTF extension maps,
        // sharing the extension maps' sampler (see @ref set_specular_map),
        // after the sheen roughness map in its order.
        void set_transmission_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_transmission_map(std::shared_ptr<texture_asset> texture);
        void set_transmission_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_transmission_map();
        void set_thickness_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_thickness_map(std::shared_ptr<texture_asset> texture);
        void set_thickness_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_thickness_map();
        void set_diffuse_transmission_map(const assets::image& image,
                                          assets::color_space space = assets::color_space::linear);
        void set_diffuse_transmission_map(std::shared_ptr<texture_asset> texture);
        void set_diffuse_transmission_map(std::shared_ptr<texture_asset> texture,
                                          const assets::texture_sampler& sampler);
        void clear_diffuse_transmission_map();
        void set_diffuse_transmission_color_map(const assets::image& image,
                                                assets::color_space space = assets::color_space::srgb);
        void set_diffuse_transmission_color_map(std::shared_ptr<texture_asset> texture);
        void set_diffuse_transmission_color_map(std::shared_ptr<texture_asset> texture,
                                                const assets::texture_sampler& sampler);
        void clear_diffuse_transmission_color_map();

        // Bind the clear coat's maps (data: linear by default), read only
        // while the clear coat factor is above 0: the clear coat map's R
        // scales the factor, the clear coat roughness map's G the
        // roughness, and the clear coat normal map, a tangent-space normal
        // map like @ref set_normal_map (and like it, read only with the
        // tangent frame), gives the layer a normal of its own in place of
        // the interpolated one. They are glTF extension maps, sharing the
        // extension maps' sampler (see @ref set_specular_map), after the
        // specular colour map in its order.
        void set_clearcoat_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_clearcoat_map(std::shared_ptr<texture_asset> texture);
        void set_clearcoat_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_clearcoat_map();
        void set_clearcoat_roughness_map(const assets::image& image,
                                         assets::color_space space = assets::color_space::linear);
        void set_clearcoat_roughness_map(std::shared_ptr<texture_asset> texture);
        void set_clearcoat_roughness_map(std::shared_ptr<texture_asset> texture,
                                         const assets::texture_sampler& sampler);
        void clear_clearcoat_roughness_map();
        void set_clearcoat_normal_map(const assets::image& image,
                                      assets::color_space space = assets::color_space::linear);
        void set_clearcoat_normal_map(std::shared_ptr<texture_asset> texture);
        void set_clearcoat_normal_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_clearcoat_normal_map();

        // Bind KHR_materials_specular's maps: the specular map's alpha
        // scales the specular factor (data: linear by default), the
        // specular colour map's RGB tints the specular colour (colour:
        // sRGB by default).
        //
        // These are the glTF extension maps, and they share one sampler:
        // without the bindless tier, each is sampled through the sampling
        // state of the first one bound, in the order specular, specular
        // colour, clear coat, clear coat roughness, clear coat normal, sheen
        // colour, sheen roughness, anisotropy, transmission, thickness,
        // diffuse transmission, diffuse transmission colour (its texture's
        // own, or the sampler its sampling names), so they take a single
        // sampler binding between them; a later map whose own
        // sampling state differs is still read with the first one's. With
        // the bindless tier, each keeps its own.
        void set_specular_map(const assets::image& image, assets::color_space space = assets::color_space::linear);
        void set_specular_map(std::shared_ptr<texture_asset> texture);
        void set_specular_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_specular_map();
        void set_specular_color_map(const assets::image& image, assets::color_space space = assets::color_space::srgb);
        void set_specular_color_map(std::shared_ptr<texture_asset> texture);
        void set_specular_color_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_specular_color_map();

        // Bind an emissive map; multiplied into the emissive term. Colour
        // data: sRGB by default.
        void set_emissive_map(const assets::image& image, assets::color_space space = assets::color_space::srgb);
        void set_emissive_map(std::shared_ptr<texture_asset> texture);
        void set_emissive_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler);
        void clear_emissive_map();

        // The standalone sampler a map read with @p sampler binds: its wrap
        // modes on U and V (W repeats) and its filters. The default's
        // filtering, linear within and between levels, filters
        // anisotropically at @p anisotropy, as the device's sampler of a
        // surface texture does (@c gpu::device::texture_anisotropy); any
        // other filtering is read exactly as named, with no anisotropy,
        // which would blur a nearest filter. A sampler with a mip filter
        // takes @p lod_bias (@c gpu::device::texture_lod_bias).
        static gpu::sampler_descriptor
        map_sampler_descriptor(const assets::texture_sampler& sampler, float anisotropy, float lod_bias);

        // Attach an image-based-lighting environment. Its irradiance,
        // prefiltered specular (the skybox mip chain) and BRDF LUT replace
        // the flat ambient term. The @ref environment must outlive the
        // material (or be cleared first); only the texture handles are
        // referenced, not owned.
        void set_environment(const environment_probe& env);

        // Detach the environment and revert to the flat ambient term.
        void clear_environment();

        // Scalar multiplier on the image-based ambient term (1 by
        // default). Has no effect on the flat ambient fallback.
        void set_ibl_intensity(float intensity);

        // Whether the vertex stream carries a tangent at location 3
        // (on by default, the position+uv+normal+tangent record every
        // primitive emits). Off, the instance reads a position+uv+normal
        // record, so meshes without tangents draw, and the normal map is
        // not sampled.
        void set_tangents(bool enabled);

        // Whether the instance draws skinned geometry: on, the vertex
        // stage reads the position+uv+normal+tangent+skin record and blends
        // each vertex by the joint palette its renderable binds in the
        // per-draw group (see @ref model::set_joint_matrices). A skinned
        // mesh and a rigid one need separate instances, since the keyword
        // selects the pipeline. Off by default.
        void set_skinned(bool enabled);

        // Whether the instance draws instanced geometry (an
        // instanced_mesh): on, the vertex stage places and tints each
        // instance by the model matrix and colour of its per-instance
        // record, in place of the draw's model matrix, and the tint
        // multiplies the base colour, so foliage and crowds are lit and
        // shadowed like any surface. An instanced mesh and a single one
        // need separate instances, since the keyword selects the pipeline.
        // Off by default.
        void set_instanced(bool enabled);

        // Whether the instance draws instanced geometry (@ref set_instanced).
        bool instanced() const;

        // Whether the surface is alpha-tested (cut out): on, the fragment
        // stage discards where the surface alpha (the base colour's alpha
        // times the albedo map's, times @ref material_params::opacity)
        // falls below @ref set_alpha_cutoff, writes the rest fully opaque,
        // and the shadow passes cut the caster out the same way. The
        // instance rebinds to the @c ALPHA_TEST variant. Off by default;
        // for a blended surface use @ref material_params::transparent
        // instead.
        void set_alpha_test(bool enabled);

        // The alpha below which an alpha-tested surface is discarded (the
        // glTF @c alphaCutoff); 0.5 by default. Read only while
        // @ref set_alpha_test is on. Lives in the parameter block, so a
        // change rebinds nothing.
        void set_alpha_cutoff(float cutoff);

        bool alpha_test() const;
        float alpha_cutoff() const;

        // Whether the shaders currently sample each map (the keyword in
        // effect, not just whether an image was bound).
        bool has_tangents() const;
        bool uses_orm_map() const;

        /**
         * @brief A bound map as a shader that indexes the device's tables
         *        reads it: its texture, invalid while the map is unbound or
         *        its texture is still loading, the sampler its sampling
         *        built, invalid where it is read through its texture's own,
         *        and that sampling.
         */
        struct sampled_map
        {
            gpu::texture texture{};
            gpu::sampler sampler{};
            assets::texture_sampler sampling{};
        };

        /** @brief The albedo map (@ref set_albedo_map). */
        sampled_map sampled_albedo_map() const;
        /** @brief The tangent-space normal map (@ref set_normal_map), whatever @ref has_tangents says. */
        sampled_map sampled_normal_map() const;
        /** @brief The packed occlusion-roughness-metalness map where one is bound, else the metalness map. */
        sampled_map sampled_metalness_map() const;
        /** @brief The roughness map, none while a packed map is bound (it holds the roughness). */
        sampled_map sampled_roughness_map() const;
        /** @brief The emissive map (@ref set_emissive_map). */
        sampled_map sampled_emissive_map() const;

        // Rebuild the per-material bind group when a bound texture asset
        // has had its texture replaced since the group was built (its
        // @c generation moved). The renderer calls this for every
        // standard instance at the top of each frame, once the device
        // frame is open and before any pass binds the group; returns
        // whether it rebuilt.
        bool refresh_texture_assets() override;

        void collect_texture_assets(std::vector<const texture_asset*>& out) const override;

    protected:
        // Opacity lives in the parameter block, so a base params change
        // re-uploads it.
        void on_params_changed() override;

    private:
        // Derive the keyword set from the bound maps and the tangent,
        // skinning and alpha-test flags, and rebind the variant if it changed.
        void update_keywords();

        // Holds the profile of the scattering colour and radius in
        // standard_subsurface_profiles(), letting go of the one held before.
        void update_subsurface_profile();

        // (Re)create the per-material bind group against the current map
        // handles, then push the latest params into the UBO.
        void rebuild_bind_group();

        // Push the PBR scalars, opacity, the IBL flags and the alpha
        // cutoff into the per-material UBO.
        void upload_params();

        assets::color m_base_color{255, 255, 255, 255};
        assets::color m_emissive{0, 0, 0, 255};
        float m_metalness{0.0f};
        float m_roughness{1.0f};
        float m_emissive_intensity{1.0f};
        float m_occlusion_strength{1.0f};
        float m_ior{1.5f};
        float m_specular_factor{1.0f};
        core::math::vec3 m_specular_color{1.0f, 1.0f, 1.0f};
        float m_clearcoat_factor{0.0f};
        float m_clearcoat_roughness{0.0f};
        core::math::vec3 m_sheen_color{0.0f, 0.0f, 0.0f};
        float m_sheen_roughness{0.0f};
        float m_anisotropy_strength{0.0f};
        float m_anisotropy_rotation{0.0f};
        core::math::vec3 m_subsurface_color{0.0f, 0.0f, 0.0f};
        float m_subsurface_radius{0.0f};
        uint32_t m_subsurface_profile{0};
        float m_transmission_factor{0.0f};
        float m_thickness{0.0f};
        float m_attenuation_distance{std::numeric_limits<float>::infinity()};
        core::math::vec3 m_attenuation_color{1.0f, 1.0f, 1.0f};
        float m_diffuse_transmission_factor{0.0f};
        core::math::vec3 m_diffuse_transmission_color{1.0f, 1.0f, 1.0f};
        float m_ibl_intensity{1.0f};
        bool m_tangents{true};
        bool m_skinned{false};
        bool m_instanced{false};
        bool m_alpha_test{false};
        float m_alpha_cutoff{0.5f};

        // One bound map: a private upload the instance owns, or a shared
        // cache texture it samples through the asset's current handle.
        struct ALPHA_API map_slot
        {
            gpu::texture owned{};
            std::shared_ptr<texture_asset> asset;
            // The asset's generation the bind group was built against.
            uint64_t generation{0};
            // The sampling the map is read with, and the sampler the
            // instance built from it when it is not the default; without
            // one, the map is read through its texture's own sampler.
            assets::texture_sampler sampling{};
            gpu::sampler sampler{};

            gpu::texture handle() const;
            bool bound() const;
        };

        // The first glTF extension map that is bound, in slot order: what
        // the first extension slot binds, whose sampler every extension map
        // is read through; null when no extension map is.
        const map_slot* extension_sampler_slot() const;

        // Drop whatever @p slot holds (freeing a private upload).
        void release_slot(map_slot& slot);
        void set_slot_image(map_slot& slot, const assets::image& image, assets::color_space space);
        void set_slot_asset(map_slot& slot,
                            std::shared_ptr<texture_asset> texture,
                            const assets::texture_sampler& sampling = {});
        void clear_slot(map_slot& slot);

        // The floats of the per-material block (iblParams, specular and the
        // rest; see standard_material.cpp).
        static constexpr std::size_t param_count = 48;

        gpu::buffer m_material_ubo{};
        // What the per-material block holds, so an upload that would write
        // the same bytes again is skipped.
        std::optional<std::array<float, param_count>> m_uploaded{};
        map_slot m_albedo_map{};
        map_slot m_normal_map{};
        map_slot m_metalness_map{};
        map_slot m_roughness_map{};
        map_slot m_emissive_map{};
        map_slot m_occlusion_map{};
        map_slot m_orm_map{};
        map_slot m_specular_map{};
        map_slot m_specular_color_map{};
        map_slot m_clearcoat_map{};
        map_slot m_clearcoat_roughness_map{};
        map_slot m_clearcoat_normal_map{};
        map_slot m_sheen_color_map{};
        map_slot m_sheen_roughness_map{};
        map_slot m_anisotropy_map{};
        map_slot m_transmission_map{};
        map_slot m_thickness_map{};
        map_slot m_diffuse_transmission_map{};
        map_slot m_diffuse_transmission_color_map{};

        // Image-based-lighting source, or null for the flat ambient
        // fallback. Non-owning: the caller keeps the @ref environment
        // alive. Only its texture handles are bound into the per-material
        // group; the @c iblParams flag in the UBO gates the shader path.
        const environment_probe* m_environment{nullptr};
    };
} // namespace rendering_engine
