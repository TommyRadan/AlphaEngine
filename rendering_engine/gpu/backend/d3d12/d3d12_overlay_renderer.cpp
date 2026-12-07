// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_overlay_renderer.cpp
 * @brief The Direct3D 12 @ref rendering_engine::gpu::overlay_renderer:
 *        Dear ImGui's Direct3D 12 renderer backend (every
 *        @c ImGui_ImplDX12_* call in the engine) driven against
 *        @c d3d12_device, and @c d3d12_device::create_overlay_renderer,
 *        which builds it.
 *
 * Compiled only when the build links ImGui (@c ALPHAENGINE_HAS_IMGUI,
 * tools configurations); otherwise the device has no overlay renderer.
 * ImGui's textures (its font atlas) and every engine texture the editor
 * shows take their shader resource views from the device's shader-visible
 * CBV/SRV/UAV heap, the one every pass list has bound, so the overlay
 * records into the debug pass's list as it stands. The pipeline is built
 * for one colour format without depth: the target the debug pass draws
 * into, the swapchain or, in HDR output, the renderer's composition
 * target. ImGui's backend takes that format once, at initialisation, so a
 * pass in another format (a new display encoding, HDR output switched)
 * draws no overlay that frame and brings the backend up again for it at
 * the next one; a pass with depth or several colours draws none.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#ifdef ALPHAENGINE_HAS_IMGUI

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>

#include <imgui.h>
#include <imgui_impl_dx12.h>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_command_encoder.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_swapchain.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_translate.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        struct d3d12_overlay_renderer final : overlay_renderer
        {
            explicit d3d12_overlay_renderer(d3d12_device& device) : m_device(device) {}

            d3d12_overlay_renderer(const d3d12_overlay_renderer&) = delete;
            d3d12_overlay_renderer& operator=(const d3d12_overlay_renderer&) = delete;

            bool do_init() override;
            void do_shutdown() override;
            void do_new_frame() override;
            void do_render(render_pass_encoder& encoder) override;
            overlay_texture do_texture(gpu::texture handle) override;
            void do_retain_textures(std::span<const uint64_t> ids) override;

        private:
            // An engine texture ImGui draws: the CPU view it was copied
            // from and the shader-visible descriptor ImGui binds.
            struct texture_binding
            {
                SIZE_T source{0};
                d3d12_descriptor_range range{};
            };

            static void allocate_descriptor(ImGui_ImplDX12_InitInfo* info,
                                            D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
                                            D3D12_GPU_DESCRIPTOR_HANDLE* gpu);
            static void free_descriptor(ImGui_ImplDX12_InitInfo* info,
                                        D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                                        D3D12_GPU_DESCRIPTOR_HANDLE gpu);

            void defer_release(d3d12_descriptor_range range);

            d3d12_device& m_device;
            bool m_live{false};
            bool m_frame_open{false};
            bool m_format_warned{false};
            // The format ImGui's pipeline was built for, and the format of
            // the pass the overlay was last asked to draw into (unknown
            // until then, when the swapchain's is taken).
            DXGI_FORMAT m_rtv_format{DXGI_FORMAT_UNKNOWN};
            DXGI_FORMAT m_target_format{DXGI_FORMAT_UNKNOWN};

            // The ranges ImGui's own textures hold, by CPU address.
            std::unordered_map<SIZE_T, d3d12_descriptor_range> m_imgui_ranges;

            // Per gpu::texture id, rebuilt when the texture's view changes
            // and pruned once the editor stops asking for it.
            std::unordered_map<uint64_t, texture_binding> m_texture_bindings;
        };

        void d3d12_overlay_renderer::allocate_descriptor(ImGui_ImplDX12_InitInfo* info,
                                                         D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
                                                         D3D12_GPU_DESCRIPTOR_HANDLE* gpu)
        {
            auto* self = static_cast<d3d12_overlay_renderer*>(info->UserData);
            d3d12_gpu_descriptor_heap& heap = self->m_device.view_heap();
            const d3d12_descriptor_range range = heap.allocate(1);
            if (range.count == 0)
            {
                LOG_ERR("overlay: the shader-visible descriptor heap is full");
                *cpu = D3D12_CPU_DESCRIPTOR_HANDLE{0};
                *gpu = D3D12_GPU_DESCRIPTOR_HANDLE{0};
                return;
            }
            *cpu = heap.cpu(range.index);
            *gpu = heap.gpu(range.index);
            self->m_imgui_ranges[cpu->ptr] = range;
        }

        // ImGui frees a texture's descriptor once the frames in flight
        // stopped drawing it, so the range returns at once.
        void d3d12_overlay_renderer::free_descriptor(ImGui_ImplDX12_InitInfo* info,
                                                     D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                                                     D3D12_GPU_DESCRIPTOR_HANDLE /*gpu*/)
        {
            auto* self = static_cast<d3d12_overlay_renderer*>(info->UserData);
            const auto it = self->m_imgui_ranges.find(cpu.ptr);
            if (it != self->m_imgui_ranges.end())
            {
                self->m_device.view_heap().free(it->second);
                self->m_imgui_ranges.erase(it);
            }
        }

        bool d3d12_overlay_renderer::do_init()
        {
            if (m_live)
            {
                return true;
            }
            ImGui_ImplDX12_InitInfo info{};
            info.Device = m_device.native();
            info.CommandQueue = m_device.queue();
            info.NumFramesInFlight = static_cast<int>(std::max(m_device.frame().frames_in_flight(), 2u));
            m_rtv_format =
                m_target_format != DXGI_FORMAT_UNKNOWN ? m_target_format : m_device.swapchain().color_format();
            info.RTVFormat = m_rtv_format;
            info.DSVFormat = DXGI_FORMAT_UNKNOWN;
            info.UserData = this;
            info.SrvDescriptorHeap = m_device.view_heap().heap();
            info.SrvDescriptorAllocFn = &allocate_descriptor;
            info.SrvDescriptorFreeFn = &free_descriptor;
            if (!ImGui_ImplDX12_Init(&info))
            {
                LOG_ERR("overlay: ImGui_ImplDX12_Init failed");
                return false;
            }
            m_live = true;
            return true;
        }

        void d3d12_overlay_renderer::do_shutdown()
        {
            if (!m_live)
            {
                return;
            }
            // Nothing in flight may still read a descriptor or ImGui's
            // buffers once they go.
            m_device.frame().wait_idle();
            for (auto& [id, binding] : m_texture_bindings)
            {
                m_device.view_heap().free(binding.range);
            }
            m_texture_bindings.clear();
            ImGui_ImplDX12_Shutdown();
            m_imgui_ranges.clear();
            m_live = false;
            m_frame_open = false;
        }

        void d3d12_overlay_renderer::do_new_frame()
        {
            if (!m_live)
            {
                return;
            }
            // ImGui's backend takes its render-target format once, at
            // initialisation: a pass in another format last frame brings it
            // up again, and its pipeline and font texture are rebuilt below.
            if (m_target_format != DXGI_FORMAT_UNKNOWN && m_target_format != m_rtv_format)
            {
                do_shutdown();
                if (!do_init())
                {
                    return;
                }
            }
            ImGui_ImplDX12_NewFrame();
            m_frame_open = true;
        }

        void d3d12_overlay_renderer::do_render(render_pass_encoder& encoder)
        {
            if (!m_live || !m_frame_open)
            {
                return;
            }
            m_frame_open = false;
            ImDrawData* draw_data = ImGui::GetDrawData();
            if (draw_data == nullptr)
            {
                return;
            }
            // Every render pass encoder this backend hands out is a
            // d3d12_render_pass_encoder; its list is null while the pass
            // records nothing (no swapchain image this frame).
            auto& pass = static_cast<d3d12_render_pass_encoder&>(encoder);
            ID3D12GraphicsCommandList* list = pass.native_list();
            if (list == nullptr)
            {
                return;
            }
            const attachment_formats& formats = pass.formats();
            if ((!formats.swapchain && formats.color_count != 1) || formats.has_depth || formats.sample_count != 1)
            {
                if (!m_format_warned)
                {
                    LOG_WRN("overlay: the pass is not one colour target without depth; the overlay is not drawn");
                    m_format_warned = true;
                }
                return;
            }
            m_target_format = formats.swapchain ? m_device.swapchain().color_format() : dxgi_format(formats.color[0]);
            if (m_target_format != m_rtv_format)
            {
                // Built for another format: brought up again for this one at
                // the next frame's start.
                return;
            }
            m_device.bind_descriptor_heaps(list);
            ImGui_ImplDX12_RenderDrawData(draw_data, list);
            pass.forget_bound_state();
        }

        overlay_texture d3d12_overlay_renderer::do_texture(gpu::texture handle)
        {
            overlay_texture result{};
            if (!m_live || !handle.valid())
            {
                return result;
            }
            d3d12_texture* tex = m_device.lookup_texture(handle);
            if (tex == nullptr || tex->srv.ptr == 0)
            {
                return result;
            }
            result.width = tex->width;
            result.height = tex->height;

            d3d12_gpu_descriptor_heap& heap = m_device.view_heap();
            texture_binding& binding = m_texture_bindings[handle.id];
            if (binding.range.count != 0 && binding.source != tex->srv.ptr)
            {
                defer_release(binding.range);
                binding = texture_binding{};
            }
            if (binding.range.count == 0)
            {
                binding.range = heap.allocate(1);
                if (binding.range.count == 0)
                {
                    m_texture_bindings.erase(handle.id);
                    return overlay_texture{};
                }
                binding.source = tex->srv.ptr;
                m_device.native()->CopyDescriptorsSimple(
                    1, heap.cpu(binding.range.index), tex->srv, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }
            result.id = heap.gpu(binding.range.index).ptr;
            return result;
        }

        // A binding dropped mid-run may still be drawn by a frame in
        // flight; its descriptor returns once the fence passes it.
        void d3d12_overlay_renderer::do_retain_textures(std::span<const uint64_t> ids)
        {
            for (auto it = m_texture_bindings.begin(); it != m_texture_bindings.end();)
            {
                if (std::find(ids.begin(), ids.end(), it->first) == ids.end())
                {
                    defer_release(it->second.range);
                    it = m_texture_bindings.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        void d3d12_overlay_renderer::defer_release(d3d12_descriptor_range range)
        {
            if (range.count == 0)
            {
                return;
            }
            d3d12_device& device = m_device;
            m_device.frame().defer([&device, range] { device.view_heap().free(range); });
        }
    } // namespace

    std::unique_ptr<overlay_renderer> d3d12_device::create_overlay_renderer()
    {
        return std::make_unique<d3d12_overlay_renderer>(*this);
    }
} // namespace rendering_engine::gpu::backend::d3d12

#else // ALPHAENGINE_HAS_IMGUI

namespace rendering_engine::gpu::backend::d3d12
{
    std::unique_ptr<overlay_renderer> d3d12_device::create_overlay_renderer()
    {
        return nullptr;
    }
} // namespace rendering_engine::gpu::backend::d3d12

#endif // ALPHAENGINE_HAS_IMGUI
