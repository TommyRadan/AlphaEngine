// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /** @brief The floats of the parameters @ref pack_aerial_perspective_block writes. */
    inline constexpr std::size_t aerial_perspective_block_floats = atmosphere_block_floats + 16;

    /**
     * @brief The std140 block @c shaders/passes/aerial_perspective.hlsl
     *        marches a view's volume with: the atmosphere's block
     *        (@ref pack_atmosphere_block), the view's rays and the range
     *        its slices span.
     */
    ALPHA_API std::array<float, aerial_perspective_block_floats>
    pack_aerial_perspective_block(const atmosphere_view& view,
                                  const aerial_perspective_rays& rays,
                                  const aerial_perspective_range& range) noexcept;

    /**
     * @brief Marches the air between the camera and the view's surfaces into
     *        a volume over the view's frustum, which everything the view
     *        draws in front of the sky is seen through.
     *
     * One compute dispatch per view (@c shaders/passes/aerial_perspective.hlsl)
     * runs @ref atmosphere_model::march_aerial_perspective along
     * @ref aerial_perspective_size by @ref aerial_perspective_size directions
     * even over the view, through the atmosphere pass's tables, into an
     * rgba16f 3D texture: the light scattered in up to each slice's distance,
     * then the transmittance up to it. The pass publishes it as
     * @ref frame_resources::aerial_perspective. The lit materials, the
     * particles and the hair read it through the scene pass's per-frame
     * group, ahead of their fog (@c shaders/include/aerial_perspective.hlsli),
     * and the volumetric clouds at their distance from the camera. With it
     * go the terms the lit materials estimate the air with instead on the
     * reduced lit path (@ref render_feature::surface_aerial_perspective),
     * whose fragment stage has no texture to spare. The order
     * the air and the fogs combine in is in the documentation of
     * @c lighting/atmosphere.hpp.
     *
     * The directions and the camera's height are all it takes of the camera,
     * so a view keeps its precision wherever the render origin is. One
     * texture serves every view in turn, as the atmosphere pass's sky-view
     * table does.
     *
     * Always in the pass list, after the atmosphere pass and ahead of the
     * scene pass. It publishes nothing, which leaves every surface as it is,
     * on a frame without an atmosphere, with
     * @ref atmosphere_settings::aerial_perspective off, without a camera, or
     * on a device whose plan (@ref render_feature::aerial_perspective) lacks
     * what it needs.
     */
    struct aerial_perspective_pass : pass
    {
        explicit aerial_perspective_pass(gpu::device& device);
        ~aerial_perspective_pass() override;

        aerial_perspective_pass(const aerial_perspective_pass&) = delete;
        aerial_perspective_pass& operator=(const aerial_perspective_pass&) = delete;

        // Uploads the view's block and publishes the volume.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::aerial_perspective;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::atmosphere, gpu::resource_state::shader_read);
            io.write(frame_resources::aerial_perspective, gpu::resource_state::storage);
        }

    private:
        // Builds the group over the atmosphere pass's tables, again only
        // when a table differs from the one it was built with.
        bool bind(gpu::texture transmittance, gpu::texture multiple_scattering);

        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        gpu::texture m_volume{};
        gpu::shader_module m_shader{};
        gpu::pipeline m_pipeline{};

        // Group 0: the parameters at 0 (a per-frame upload slice, bound by
        // offset), the transmittance table at 1, the multiple-scattering
        // table at 2 and the volume at 3.
        gpu::bind_group_layout m_layout{};
        gpu::bind_group m_group{};
        gpu::texture m_bound_transmittance{};
        gpu::texture m_bound_multiple_scattering{};

        // This view's block in the device's upload buffer.
        uint32_t m_block_offset{0};

        // Whether the device runs the pass, and whether this view's
        // record() does, decided by prepare().
        bool m_supported{false};
        bool m_marches{false};
    };
} // namespace rendering_engine
