// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/path_tracing_scene.hpp>
#include <rendering_engine/lighting/traced_lights.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    struct render_world;
    class path_tracing_map_array;
    class ray_tracing_scene;

    /** @brief How the reference path tracer traces. */
    struct path_tracer_settings
    {
        /** @brief The paths each pixel accumulates before the image stops changing. */
        uint32_t samples{256};
        /** @brief The paths each pixel adds a frame. */
        uint32_t samples_per_frame{1};
        /** @brief The surfaces a path may bounce off after the first it meets. */
        uint32_t bounces{8};
        /** @brief The seed of every path's random numbers: the same seed traces the same image. */
        uint32_t seed{1};
        /** @brief How far off a surface a ray starts, in world units. */
        float ray_bias{0.001f};
        /**
         * @brief Whether the hits read their maps from the map array
         *        (@c path_tracing_map_array) even where the device has the
         *        bindless tier.
         */
        bool map_array{false};
    };

    /**
     * @brief The reference path tracer: the view's scene colour path traced
     *        from its camera through the world's meshes, accumulated over
     *        frames (@c shaders/passes/path_trace.hlsl).
     *
     * Registered at the end of the scene stage while
     * @c graphics_settings::path_tracer asks for samples, on a device with
     * compute. Each frame it gathers the world's placed, rigid meshes whose
     * geometry kept its triangles (@ref path_tracing_instance_of, the asset
     * cache keeping them while the tracer runs) and, when their signature
     * changed, builds their hierarchy again on the CPU and uploads it
     * (@ref build_path_tracing_scene). Every view keeps its own sum of
     * paths per pixel, which restarts when the scene, the lights, the
     * sky, the camera or the view's size changes, and adds
     * @ref path_tracer_settings::samples_per_frame paths a pixel a frame
     * until it holds @ref path_tracer_settings::samples, then holds still;
     * a fullscreen draw writes each pixel's average over the scene colour
     * (@c shaders/passes/path_trace_resolve.hlsl), which the post chain
     * tonemaps as usual, so @c --screenshot captures it.
     *
     * It runs on every backend with compute: five storage buffers, no ray
     * queries, atomics or bindless textures. Each hit also samples its
     * standard material's albedo, normal, metalness (or packed), roughness
     * and emissive maps (@c PATH_TRACE_MAPS), at the texture coordinates the
     * hit interpolates and turned through the tangent frame they span, read
     * from a sixth buffer: through the bindless tables where the device has
     * them, else (or with @ref path_tracer_settings::map_array) from a
     * texture array every map the traced materials read is resampled into
     * (@c PATH_TRACE_MAP_ARRAY, @c path_tracing_map_array), its layers drawn
     * at the head of the pass's record; where neither can be built it reads
     * the factors alone and says so once. Handed the renderer's
     * ray-tracing scene (on a device with ray queries, built with its
     * surfaces), it walks that through inline ray queries instead
     * (@c PATH_TRACE_RAY_QUERY), each instance's material uploaded in the
     * order of the top level's instances
     * (@c ray_tracing_scene::instance_materials), with the triangles'
     * texture coordinates from the scene's (@c ray_tracing_scene::texcoords);
     * the scene is then not built again on the CPU, but its signature still
     * restarts the sum.
     */
    class path_tracer_pass final : public pass
    {
    public:
        /**
         * @brief The tracer over @p world on @p device; with @p hardware, on a
         *        device with ray queries, it builds the hardware traversal,
         *        whose rays walk the ray-tracing scene @ref set_hardware_scene
         *        hands it (@ref can_use_hardware says whether it could).
         */
        path_tracer_pass(gpu::device& device,
                         const render_world& world,
                         const path_tracer_settings& settings,
                         bool hardware = false);
        ~path_tracer_pass() override;

        path_tracer_pass(const path_tracer_pass&) = delete;
        path_tracer_pass& operator=(const path_tracer_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::path_tracer;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_color);
            io.write(frame_resources::scene_color);
        }

        /** @brief Whether the device and the pass can trace: compute and both pipelines. */
        bool supported() const noexcept
        {
            return m_supported;
        }

        /** @brief Whether its hits sample their materials' maps. */
        bool reads_maps() const noexcept
        {
            return m_maps;
        }

        /** @brief Whether they read them from the map array rather than through the bindless tables. */
        bool reads_map_array() const noexcept
        {
            return m_map_array != nullptr;
        }

        /** @brief Whether the hardware traversal was asked for and could be built. */
        bool can_use_hardware() const noexcept
        {
            return m_hardware_kernel.pipeline.valid();
        }

        /**
         * @brief Whether its rays walk the hardware ray-tracing scene: it could
         *        build the hardware traversal (@ref can_use_hardware) and was
         *        handed the scene (@ref set_hardware_scene). Otherwise they walk
         *        the software hierarchy.
         */
        bool uses_hardware() const noexcept
        {
            return m_hardware != nullptr;
        }

        /**
         * @brief The renderer's ray-tracing scene, made with its surfaces and
         *        its meshes that cast no shadow, which the hardware traversal
         *        walks; ignored where @ref can_use_hardware is false.
         */
        void set_hardware_scene(const ray_tracing_scene* scene) noexcept;

        /** @brief The paths each pixel of the view @p ctx renders holds, for a tool or a test. */
        uint32_t samples(const frame_context& ctx) const;

        /** @brief The meshes the scene last left out for being skinned or morphed. */
        uint32_t skipped_meshes() const noexcept
        {
            return m_skipped;
        }

    private:
        struct view_state;

        // One variant of the tracing kernel.
        struct kernel
        {
            gpu::shader_module shader{};
            gpu::bind_group_layout layout{};
            gpu::pipeline pipeline{};

            void release(gpu::device& device);
        };

        bool make_kernel(bool hardware, bool maps, kernel& out);
        path_tracing_map_resolver map_resolver() const;
        void update_scene(bool build);
        bool update_instance_materials();
        void update_lights(const frame_context& ctx);
        gpu::buffer storage_buffer(const void* data, size_t size, const char* debug_name);
        void replace(gpu::buffer& held, gpu::buffer next);

        gpu::device* m_device{nullptr};
        const render_world* m_world{nullptr};
        const ray_tracing_scene* m_hardware{nullptr};
        path_tracer_settings m_settings{};
        bool m_supported{false};
        // Whether the hits read their maps, and the empty groups below the
        // bindless one.
        bool m_maps{false};
        gpu::bind_group_layout m_empty_layout{};
        // The array the maps are resampled into, where they are read from one.
        std::unique_ptr<path_tracing_map_array> m_map_array;
        uint64_t m_frame{0};

        kernel m_software_kernel{};
        gpu::shader_module m_resolve_vertex{};
        gpu::shader_module m_resolve_fragment{};
        gpu::buffer m_resolve_vertices{};
        gpu::bind_group_layout m_resolve_layout{};
        gpu::pipeline m_resolve_pipeline{};

        // The hardware traversal's kernel, and the materials of the top
        // level's instances with their signature.
        kernel m_hardware_kernel{};
        std::vector<path_tracing_material_record> m_instance_records;
        uint64_t m_instance_signature{0};
        gpu::buffer m_instance_materials{};

        // The scene as last uploaded, and what it was built from.
        std::vector<path_tracing_instance> m_instances;
        uint64_t m_scene_signature{0};
        bool m_scene_built{false};
        uint32_t m_node_count{0};
        uint32_t m_skipped{0};
        // The meshes the software hierarchy last left out for keeping no
        // triangles, warned of when it changes.
        uint32_t m_untraced{0};
        gpu::buffer m_triangles{};
        gpu::buffer m_nodes{};
        gpu::buffer m_materials{};
        gpu::buffer m_texcoords{};
        // A version that moves with every upload, so the views rebuild their groups.
        uint64_t m_scene_version{0};

        // The lights as last uploaded, and their signature.
        std::vector<traced_light> m_light_records;
        uint64_t m_light_signature{0};
        gpu::buffer m_lights{};
        uint32_t m_light_count{0};

        // What prepare() picked for record().
        view_state* m_state{nullptr};
        gpu::render_target m_target{};
        uint32_t m_trace_offset{0};
        uint32_t m_resolve_offset{0};
        bool m_restart{false};
        bool m_trace{false};
        bool m_runs{false};
    };
} // namespace rendering_engine
