// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_overlay_renderer.cpp
 * @brief The Metal device's ImGui overlay renderer, over ImGui's Metal
 *        backend in its metal-cpp form (@c IMGUI_IMPL_METAL_CPP).
 *
 * Every @c ImGui_ImplMetal_* call is here. The backend builds its
 * pipeline from the render pass it draws into, which it learns when this
 * renderer hands it the swapchain pass's descriptor right before it
 * records the draw data, so a rebuilt swapchain needs nothing more. An
 * image widget draws a texture by its @c MTL::Texture, retained here until
 * @ref retain_textures drops it.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_overlay_renderer.hpp>

#if defined(ALPHAENGINE_HAS_IMGUI)
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#define IMGUI_IMPL_METAL_CPP
#include <imgui.h>
#include <imgui_impl_metal.h>
#endif

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_command_encoder.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>

namespace rendering_engine::gpu::backend::metal
{
#if defined(ALPHAENGINE_HAS_IMGUI)
    namespace
    {
        class mtl_overlay_renderer final : public overlay_renderer
        {
        public:
            explicit mtl_overlay_renderer(mtl_device& device) : m_device(device) {}

            bool do_init() override
            {
                if (!ImGui_ImplMetal_Init(m_device.native_device()))
                {
                    LOG_ERR("overlay: ImGui_ImplMetal_Init failed");
                    return false;
                }
                m_live = true;
                return true;
            }

            void do_shutdown() override
            {
                if (!m_live)
                {
                    return;
                }
                for (const auto& [id, registered] : m_textures)
                {
                    m_device.release_deferred(registered);
                }
                m_textures.clear();
                ImGui_ImplMetal_Shutdown();
                m_live = false;
            }

            void do_new_frame() override
            {
                m_frame_open = m_live;
            }

            void do_render(render_pass_encoder& encoder) override
            {
                if (!m_frame_open)
                {
                    return;
                }
                m_frame_open = false;
                auto* const pass = dynamic_cast<mtl_render_pass_encoder*>(&encoder);
                ImDrawData* const draw_data = ImGui::GetDrawData();
                if (pass == nullptr || pass->native_encoder() == nullptr || pass->pass_descriptor() == nullptr ||
                    draw_data == nullptr)
                {
                    return;
                }
                NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
                ImGui_ImplMetal_NewFrame(pass->pass_descriptor());
                ImGui_ImplMetal_RenderDrawData(draw_data, pass->command_buffer(), pass->native_encoder());
                pool->release();
                // ImGui bound its own pipeline, buffers and scissor.
                pass->invalidate_state();
            }

            overlay_texture do_texture(gpu::texture handle) override
            {
                const mtl_texture* record = m_device.lookup_texture(handle);
                if (record == nullptr || record->texture == nullptr)
                {
                    return {};
                }
                MTL::Texture*& registered = m_textures[handle.id];
                if (registered != record->texture)
                {
                    // A texture recreated under the same handle is registered again.
                    m_device.release_deferred(registered);
                    registered = record->texture;
                    registered->retain();
                }
                return overlay_texture{
                    reinterpret_cast<uint64_t>(registered), record->descriptor.width, record->descriptor.height};
            }

            void do_retain_textures(std::span<const uint64_t> ids) override
            {
                const std::unordered_set<uint64_t> kept(ids.begin(), ids.end());
                for (auto it = m_textures.begin(); it != m_textures.end();)
                {
                    if (kept.count(it->first) == 0)
                    {
                        // A frame in flight may still draw it.
                        m_device.release_deferred(it->second);
                        it = m_textures.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }
            }

        private:
            mtl_device& m_device;
            std::unordered_map<uint64_t, MTL::Texture*> m_textures;
            bool m_live{false};
            bool m_frame_open{false};
        };
    } // namespace

    std::unique_ptr<overlay_renderer> make_overlay_renderer(mtl_device& device)
    {
        return std::make_unique<mtl_overlay_renderer>(device);
    }
#else
    std::unique_ptr<overlay_renderer> make_overlay_renderer(mtl_device& /*device*/)
    {
        return nullptr;
    }
#endif
} // namespace rendering_engine::gpu::backend::metal
