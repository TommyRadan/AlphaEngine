// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file irradiance_volume_component.hpp
 * @brief A box of irradiance probes at its node, which lights what moves
 *        through it with the bounced light baked into its probes.
 *
 * The box is @ref irradiance_volume_component::size across, centred on the
 * node and turned with it (its scale ignored), with probes about
 * @ref irradiance_volume_component::spacing apart. runtime::bake_lighting
 * bakes them (assets/irradiance_volume.hpp) into a @c .irradiance.ktx2
 * asset the component then names as its @ref irradiance_volume_component::baked
 * volume; the render extraction writes it into the scene's render world as
 * an irradiance volume proxy, and every lit draw without a lightmap inside
 * the box takes its diffuse ambient from the probes. A volume baked for
 * another box keeps its own size and probes until it is baked again.
 *
 * A @ref irradiance_volume_component::dynamic volume is lit by probes the
 * renderer updates on the GPU as the scene and its lights change
 * (rendering_engine::dynamic_irradiance: a budget of probes a frame, each
 * tracing rays through the scene with ray queries), over the box and the
 * spacing it has now; on a device without ray queries, or with
 * graphics.dynamic_gi off, it lights with its baked probes as any volume
 * does.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include <assets/irradiance_volume.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <runtime/render_pose_stamp.hpp>

namespace rendering_engine
{
    struct render_world;
}

namespace runtime
{
    struct node;
    struct engine_services;

    /** @brief A baked irradiance volume and the asset path it was read from. */
    struct irradiance_volume_asset
    {
        std::string path;
        assets::irradiance_volume volume;
    };

    /**
     * @brief Reads the baked irradiance volume at @p path (a @c .irradiance.ktx2
     *        asset), or its cooked file where the asset database in
     *        @p services names one; null, with the reason logged, when there
     *        is none or it is not one. Each call reads the file afresh, so a
     *        volume baked again is read as it now is.
     */
    ALPHA_API std::shared_ptr<const irradiance_volume_asset> load_irradiance_volume(const std::string& path,
                                                                                    const engine_services* services);

    /** @brief A box of baked irradiance probes at its node. */
    struct ALPHA_API irradiance_volume_component
    {
        irradiance_volume_component() = default;

        /** @brief Creates the volume's proxy in the scene's render world. */
        void on_attach(node& owner);

        /** @brief Removes the proxy. */
        void on_destroy();

        /** @brief Writes the node's pose and the baked volume into the proxy (render extraction). */
        void extract(const node& owner);

        /** @brief Follows the node's active state: an inactive volume lights nothing. */
        void on_active_changed(node& owner, bool active);

        /** @brief The box the next bake places probes through, in world units. */
        const core::math::vec3& size() const noexcept
        {
            return m_size;
        }

        /** @brief Sets @ref size, each extent at least 0.01. */
        void set_size(const core::math::vec3& size) noexcept;

        /** @brief About how far apart the next bake places the probes, in world units. */
        float spacing() const noexcept
        {
            return m_spacing;
        }

        /** @brief Sets @ref spacing, at least 0.05. */
        void set_spacing(float spacing) noexcept;

        /** @brief The probes along each axis the next bake places: assets::irradiance_probe_counts. */
        std::array<uint32_t, 3> probe_counts() const noexcept
        {
            return assets::irradiance_probe_counts(m_size, m_spacing);
        }

        /** @brief The baked volume the box lights with, or null before it is baked. */
        const std::shared_ptr<const irradiance_volume_asset>& baked() const noexcept
        {
            return m_baked;
        }

        /** @brief Sets @ref baked; null lights nothing. */
        void set_baked(std::shared_ptr<const irradiance_volume_asset> volume) noexcept;

        /** @brief Whether the renderer updates the probes as the scene changes (see the file's description). */
        bool dynamic() const noexcept
        {
            return m_dynamic;
        }

        /** @brief Sets @ref dynamic. */
        void set_dynamic(bool dynamic) noexcept;

        /** @brief The volume's proxy in its scene's render world. */
        rendering_engine::irradiance_volume_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        core::math::vec3 m_size{10.0f, 4.0f, 10.0f};
        float m_spacing{1.0f};
        bool m_active{true};
        std::shared_ptr<const irradiance_volume_asset> m_baked{};
        bool m_dynamic{false};
        // The blank probes of the box and spacing a dynamic volume has now,
        // made again when either changes.
        std::shared_ptr<const assets::irradiance_volume> m_dynamic_probes{};
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::irradiance_volume_proxy_handle m_proxy{};
        render_pose_stamp m_placed{};
    };
} // namespace runtime
