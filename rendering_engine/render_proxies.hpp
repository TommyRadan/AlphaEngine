// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_proxies.hpp
 * @brief The renderer's copies of what the world places: light and camera
 *        proxies (mesh and UI proxies are in mesh_proxy.hpp and
 *        ui_proxy.hpp), the handles that name every proxy in a
 *        @ref render_world, and the layer bits drawables and cameras filter
 *        each other by.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>

#include <assets/irradiance_volume.hpp>
#include <assets/reflection_capture.hpp>
#include <core/math/frustum.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/pool.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/post_settings.hpp>

namespace assets
{
    struct ies_table;
}

namespace rendering_engine
{
    struct material;

    // Bit 0: the layer every mesh proxy is on by default
    // (@ref mesh_description::layer_mask). A pass or camera that does not
    // care about layers filters with @ref layer_all, which includes this
    // bit, so nothing is excluded until a caller narrows either side.
    constexpr uint32_t layer_default = 1u << 0;

    // Editor-only geometry: the debug geometry (the editor's ground grid and
    // the debug-draw line batches) carries this bit instead of
    // @ref layer_default. It is included in @ref layer_all, so a fresh
    // camera still renders it and nothing changes visually by default; a
    // game builds a camera whose @ref camera::set_culling_mask clears this
    // bit to hide editor gizmos from gameplay views while an editor viewport
    // (the default mask) keeps seeing them.
    constexpr uint32_t layer_editor = 1u << 31;

    // Every layer bit set: the default @ref camera::culling_mask and the
    // default shadow-pass caster mask, so nothing is excluded by layer
    // until a caller narrows one of them.
    constexpr uint32_t layer_all = ~0u;

    // Discriminator for the concrete light kind. The scene pass reads
    // it to route each light into the matching slot of the packed lights
    // UBO without a dynamic_cast.
    enum class light_type
    {
        ambient,
        directional,
        point,
        spot,
        rect,
        disc,
        tube,
    };

    /** @brief Whether @p type is an area light: a rect, disc or tube, shaded through linearly transformed cosines. */
    constexpr bool is_area_light(light_type type) noexcept
    {
        return type == light_type::rect || type == light_type::disc || type == light_type::tube;
    }

    struct light_proxy_tag;
    struct camera_proxy_tag;
    struct mesh_proxy_tag;
    struct ui_proxy_tag;
    struct reflection_probe_proxy_tag;
    struct irradiance_volume_proxy_tag;

    /** @brief Names a @ref light_proxy in the @ref render_world that created it. */
    using light_proxy_handle = core::pool_handle<light_proxy_tag>;

    /** @brief Names a @ref camera_proxy in the @ref render_world that created it. */
    using camera_proxy_handle = core::pool_handle<camera_proxy_tag>;

    /** @brief Names a @ref mesh_proxy in the @ref render_world that created it. */
    using mesh_proxy_handle = core::pool_handle<mesh_proxy_tag>;

    /** @brief Names a @ref ui_proxy in the @ref render_world that created it. */
    using ui_proxy_handle = core::pool_handle<ui_proxy_tag>;

    /** @brief Names a @ref reflection_probe_proxy in the @ref render_world that created it. */
    using reflection_probe_proxy_handle = core::pool_handle<reflection_probe_proxy_tag>;

    /** @brief Names an @ref irradiance_volume_proxy in the @ref render_world that created it. */
    using irradiance_volume_proxy_handle = core::pool_handle<irradiance_volume_proxy_tag>;

    /**
     * @brief Everything the renderer reads about one light: its kind, its
     *        emission, its world-space pose and its shadow flag.
     *
     * A plain copy owned by the @ref render_world. Whoever created it (a
     * @c runtime::light_component, through the world's extraction step)
     * writes it before the frame renders; the passes only read it, so a light
     * cannot change under a pass mid-frame.
     */
    struct light_proxy
    {
        light_type type{light_type::ambient};

        // Linear RGB radiance, multiplied by @ref intensity before upload.
        core::math::vec3 color{1.0f, 1.0f, 1.0f};
        float intensity{1.0f};

        // World-space point the light radiates from (point and spot), or its
        // centre (an area light).
        core::math::vec3 position{0.0f, 0.0f, 0.0f};

        // World-space direction the light travels along, from the source
        // toward the scene (directional and spot), or the normal of the face
        // it emits from (rect and disc). Need not be normalized; the passes
        // normalize it.
        core::math::vec3 direction{0.0f, 0.0f, -1.0f};

        // A rect's width axis, a disc's first radius axis or a tube's axis,
        // in world space and at right angles to @ref direction (its owner's
        // world +Y); a rect's height axis, and a disc's second radius axis,
        // is cross(direction, tangent).
        core::math::vec3 tangent{0.0f, 1.0f, 0.0f};

        // A rect's width and height, in world units, and whether it emits
        // from both faces.
        float width{1.0f};
        float height{1.0f};
        bool two_sided{false};

        // A disc's or a tube's radius and a tube's length, in world units.
        float radius{0.5f};
        float length{1.0f};

        // Distance at which a point or spot light's falloff, or an area
        // light's light measured from its centre, is windowed to nothing (see
        // shaders/include/lights.hlsli); 0 means no range.
        float range{0.0f};

        // Point and spot attenuation: 1 / (constant + linear*d + quadratic*d*d),
        // times the range window.
        float constant_attenuation{1.0f};
        float linear_attenuation{0.0f};
        float quadratic_attenuation{1.0f};

        // Spot cone half-angles, in radians: full intensity inside
        // @ref inner_angle, nothing past @ref outer_angle.
        float inner_angle{0.349065850f};
        float outer_angle{0.523598776f};

        // The IES profile a point or spot light is shaped by
        // (assets/ies_profile.hpp), its nadir along @ref direction and its
        // horizontal angle 0 along @ref tangent; null for none. Shared with
        // whoever loaded it, so the renderer keeps one layer per table
        // however many lights name it (lighting/light_profiles.hpp).
        std::shared_ptr<const assets::ies_table> ies_profile;

        // The light function a spot, point or directional light's colour is
        // multiplied by (lighting/light_functions.hpp): an instance of a
        // light function graph's template, which its owner keeps; null for
        // none. A directional light's function covers a tile of
        // @ref light_function_size metres of its plane.
        std::shared_ptr<material> light_function;
        float light_function_size{10.0f};

        // Whether the light renders a shadow map (directional, point, spot
        // and area lights): the first directional one, and the view's most
        // relevant point, spot and area ones, as many as the shadow
        // settings allow of each kind and the shadow atlas holds (see
        // @ref view_lights).
        bool cast_shadow{false};
    };

    /**
     * @brief The rectangle of its target a camera draws into, as fractions
     *        of the target's width and height from its top-left corner.
     *        The whole target by default.
     */
    struct camera_viewport
    {
        float x{0.0f};
        float y{0.0f};
        float width{1.0f};
        float height{1.0f};

        constexpr bool operator==(const camera_viewport& other) const noexcept = default;

        /** @brief Whether the rectangle covers the whole target. */
        constexpr bool whole() const noexcept
        {
            return x == 0.0f && y == 0.0f && width == 1.0f && height == 1.0f;
        }
    };

    /**
     * @brief Everything the renderer reads about one camera: where it looks
     *        from, how it projects, which layers it renders and how it
     *        ranks against the other cameras.
     *
     * A plain copy owned by the @ref render_world, written by whoever created
     * it (a @c runtime::camera_component, through the world's extraction
     * step) before the frame renders. @ref view, @ref projection and
     * @ref frustum are kept consistent with @ref world by that writer, so a
     * pass reads them without recomputing anything.
     */
    struct camera_proxy
    {
        // The camera's world matrix: its translation is the eye, its +X
        // column the forward and its +Z column the up (see
        // @ref view_matrix_from_world).
        core::math::mat4 world{};

        // World-to-view matrix derived from @ref world, and the unjittered
        // projection.
        core::math::mat4 view{};
        core::math::mat4 projection{};

        // The unjittered view frustum (@c projection * @c view), for culling.
        core::math::frustum frustum{};

        // Layer bits the camera renders; see @ref layer_all.
        uint32_t culling_mask{layer_all};

        // Arbitration: among the enabled cameras without a view of their
        // own (@ref own_view) the highest priority renders the main view, a
        // tie goes to the one tagged main, then to the one created last (see
        // @ref render_world::active_camera). Among the views of their own,
        // the order they render in (see @ref collect_views).
        int priority{0};
        bool main{false};
        bool enabled{true};

        // How many times the camera was cut (@c runtime::camera_component::cut):
        // a frame whose count moved since the previous frame drawn through
        // this camera reprojects nothing from before it — the temporal-AA
        // history restarts and the motion vectors report no motion.
        uint64_t cut_revision{0};

        // Where the camera's image lands: a render texture's target and its
        // pixel size, or an invalid target for the swapchain; and the
        // rectangle of it the camera draws into. A camera with a target or
        // a rectangle short of the whole swapchain renders a view of its
        // own every frame it is enabled; the others compete for the main
        // view (see @ref render_world::active_camera).
        gpu::render_target target{};
        uint32_t target_width{0};
        uint32_t target_height{0};
        camera_viewport viewport{};

        // The scene's size against the camera's output size, or 0 for the
        // renderer's (graphics_settings::render_scale).
        float render_scale{0.0f};

        // The ambient occlusion the camera's view is shaded with, or empty
        // for the renderer's (post_settings::ambient_occlusion).
        std::optional<ambient_occlusion_settings> ambient_occlusion{};

        // The camera's lens, whose depth of field the view blurs while it
        // is on (see @ref lens_settings and @c depth_of_field_pass).
        lens_settings lens{};

        /** @brief Whether the camera renders a view of its own rather than competing for the main view. */
        bool own_view() const noexcept
        {
            return target.valid() || !viewport.whole();
        }
    };

    /**
     * @brief Everything the renderer reads about one local reflection probe:
     *        where it captures the scene from and the box it reflects and
     *        influences.
     *
     * A probe captures the scene around its centre, the translation of
     * @ref world, into the reflection probe atlas (see
     * @c lighting/reflection_probes.hpp) and lends that capture to every
     * surface inside its box: the box centred on the probe, oriented by
     * @ref world's rotation, @ref half_extents across, which the lit
     * materials both blend the probe in by and project its reflections onto,
     * so a room's walls reflect where they stand rather than at infinity.
     * A plain copy owned by the @ref render_world, written by its owner (a
     * @c runtime::reflection_probe_component) before the frame.
     */
    struct reflection_probe_proxy
    {
        // The probe's pose: its translation is the capture point and the
        // box's centre, its rotation the box's orientation. Scale is ignored;
        // the box's size is @ref half_extents.
        core::math::mat4 world{1.0f};

        // Half the box's size along each of its axes, in world units.
        core::math::vec3 half_extents{5.0f, 5.0f, 5.0f};

        // How far inside the box, from each face, the probe fades from full
        // weight to none, so neighbouring probes and the environment blend
        // across the band instead of meeting at a seam.
        float blend_distance{0.5f};

        // Scale on the captured radiance.
        float intensity{1.0f};

        // Where boxes overlap, the probe of the higher priority is blended
        // in first; of two equal ones, the smaller box.
        int priority{0};

        // Whether the probe contributes and is captured.
        bool enabled{true};

        // Moved by the owner to have the probe captured again: a change to
        // its pose or box, or a request to follow a changed scene.
        uint64_t revision{0};

        // A baked capture the atlas takes in place of capturing the probe
        // (assets/reflection_capture.hpp), or none. One whose levels do not
        // fit the atlas is warned about and the probe captured as usual.
        std::shared_ptr<const assets::reflection_capture> capture{};
    };

    /**
     * @brief A baked irradiance volume the frame's draws without a lightmap
     *        take their diffuse ambient from (assets/irradiance_volume.hpp).
     *
     * A plain copy owned by the @ref render_world, written by its owner (a
     * runtime::irradiance_volume_component). The baked lighting
     * (lighting/baked_lighting.hpp) gives each drawn volume a page of its
     * array and lists it for the lit materials.
     */
    struct irradiance_volume_proxy
    {
        // The volume's pose: its translation is the box's centre, its
        // rotation the box's orientation. Scale is ignored; the box's size is
        // the baked volume's own, in world units.
        core::math::mat4 world{1.0f};

        // Whether the volume lights anything.
        bool enabled{true};

        // The baked probes, or none: a volume without them lights nothing.
        std::shared_ptr<const assets::irradiance_volume> volume{};

        // For a dynamic volume, its grid's probes, blank, which the dynamic
        // irradiance (lighting/dynamic_irradiance.hpp) writes on the GPU
        // where the renderer runs it, in place of the baked ones; none for
        // a volume that is only baked.
        std::shared_ptr<const assets::irradiance_volume> dynamic{};
    };
} // namespace rendering_engine
