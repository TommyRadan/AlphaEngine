// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_set>
#include <vector>

#include <assets/reflection_capture.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/reflection_probes.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct command_encoder;
        struct device;
    } // namespace gpu

    struct render_world;

    /**
     * @brief The renderer's local reflection probes on the GPU: the atlas
     *        their captures live in, the capture of one face a frame, and the
     *        records the lit materials blend them by.
     *
     * Each frame, before the views are collected, @ref update brings the
     * @ref reflection_probe_schedule up to the world's probes and picks the
     * face to capture, if any; the renderer then renders a capture view of
     * that face (@ref capture_camera: from the probe's centre, a 90-degree
     * square frustum along the face, through the shadow and scene stages
     * alone, so the image is the scene's radiance before any post
     * processing) and records @ref record_capture after it. That stores the
     * face into the capture cube (@c passes/reflection_probe_store.hlsl, by
     * the direction each cube texel looks along, so the face is right
     * whichever way up the view was rendered) and, after the last face,
     * builds the cube's mip chain (@c reflection_probe_downsample.hlsl) and
     * prefilters it into the probe's layer of the atlas, a 2D array in the
     * octahedral layout whose mips hold rising roughness, GGX-convolved as
     * the environment probe's specular cube is
     * (@c reflection_probe_prefilter.hlsl). A probe is blended once its
     * layer holds a capture; its earlier capture stays in place while it is
     * captured again.
     *
     * @ref upload writes the records of the ready probes, in the order a
     * fragment blends them (@ref pack_reflection_probes), once per frame
     * inside the frame bracket; @ref data is what the renderer publishes to
     * every view as @ref frame_resources::reflection_probes. On a device
     * without compute nothing is captured and no probe is blended.
     */
    class ALPHA_API reflection_probe_atlas
    {
    public:
        /**
         * @brief An atlas of @p layers probes (at least two), each captured
         *        at @p resolution texels a cube face and stored at
         *        @p resolution squared in the octahedral layout.
         */
        reflection_probe_atlas(gpu::device& device, uint32_t resolution, uint32_t layers);
        ~reflection_probe_atlas();

        reflection_probe_atlas(const reflection_probe_atlas&) = delete;
        reflection_probe_atlas& operator=(const reflection_probe_atlas&) = delete;

        /**
         * @brief Brings the schedule up to @p world's probes and picks this
         *        frame's capture. Between frames, before the views.
         */
        void update(const render_world& world);

        /** @brief The face to capture this frame, picked by @ref update. */
        const std::optional<reflection_probe_capture>& capture() const noexcept
        {
            return m_capture;
        }

        /**
         * @brief The camera @ref capture's face is rendered through: at the
         *        probe's centre, looking along the face, a 90-degree square
         *        frustum, culling the editor's layer. Valid while
         *        @ref capture holds a face.
         */
        const camera_proxy& capture_camera() const noexcept
        {
            return m_capture_camera;
        }

        /** @brief The pixel size a capture view renders at. */
        uint32_t resolution() const noexcept
        {
            return m_resolution;
        }

        /** @brief Writes the ready probes' records. Once per frame, inside the frame bracket. */
        void upload();

        /**
         * @brief Records the store of @ref capture's face from
         *        @p scene_color, the HDR image the capture view rendered, and,
         *        after the last face, the probe's prefilter into its layer;
         *        then marks the face captured. Inside the frame bracket,
         *        after the capture view's passes recorded.
         */
        void record_capture(gpu::command_encoder& encoder, gpu::texture scene_color);

        /** @brief What every view's passes read (@ref frame_resources::reflection_probes). */
        reflection_probe_data data() const noexcept;

        /**
         * @brief @p probe's capture as its layer holds it, read back from the
         *        device (waiting for the work that wrote it): the atlas's
         *        levels, the sharpest first, ready for
         *        @c assets::encode_reflection_capture. None while the probe
         *        holds no layer or its layer no capture yet. For tools, not
         *        the frame loop.
         */
        std::optional<assets::reflection_capture> read_capture(reflection_probe_proxy_handle probe) const;

    private:
        struct pipeline_set
        {
            gpu::shader_module shader{};
            gpu::bind_group_layout layout{};
            gpu::pipeline pipeline{};
        };

        // Whether @p probe's baked capture fits the atlas (warned about
        // once when it does not).
        bool takes_capture(const reflection_probe_proxy& probe);

        // Uploads each baked probe's capture into its layer when the layer
        // does not hold it yet.
        void upload_baked(const render_world& world);

        void release_pipeline(pipeline_set& set);
        void release_store_group();

        gpu::device* m_device{nullptr};
        uint32_t m_resolution{0};
        uint32_t m_atlas_mips{1};
        uint32_t m_cube_mips{1};
        bool m_supported{false};

        reflection_probe_schedule m_schedule;
        std::optional<reflection_probe_capture> m_capture{};
        camera_proxy m_capture_camera{};
        // The view-projection the capture view renders with, which the
        // store projects each cube direction through.
        core::math::mat4 m_capture_view_projection{1.0f};

        // The atlas, the capture cube and the probe records.
        gpu::texture m_atlas{};
        gpu::texture m_cube{};
        gpu::buffer m_probes{};
        uint32_t m_probe_count{0};
        std::vector<reflection_probe_entry> m_entries;
        std::vector<gpu_reflection_probe> m_packed;

        pipeline_set m_store{};
        pipeline_set m_downsample{};
        pipeline_set m_prefilter{};

        // The store's group, over the capture view's scene colour it was
        // built for; the downsample's per cube mip; the prefilter's per
        // atlas mip.
        gpu::bind_group m_store_group{};
        gpu::texture m_store_source{};
        std::vector<gpu::bind_group> m_downsample_groups;
        std::vector<gpu::bind_group> m_prefilter_groups;

        // The baked capture each layer holds, if any, and the captures
        // already warned about as not fitting.
        std::vector<std::shared_ptr<const assets::reflection_capture>> m_layer_captures;
        std::unordered_set<const assets::reflection_capture*> m_misfits;
    };
} // namespace rendering_engine
