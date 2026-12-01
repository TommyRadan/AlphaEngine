// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_overlay_renderer.cpp
 * @brief The Direct3D 12 @ref rendering_engine::gpu::overlay_renderer and
 *        @c d3d12_device::create_overlay_renderer, which builds it.
 *
 * Compiled only when the build links ImGui (@c ALPHAENGINE_HAS_IMGUI,
 * tools configurations); otherwise the device has no overlay renderer.
 * It takes ImGui's renderer role, so the editor runs its panels on this
 * backend, and acknowledges every texture ImGui asks for without drawing
 * the overlay.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#ifdef ALPHAENGINE_HAS_IMGUI

#include <cstdint>
#include <memory>
#include <span>

#include <imgui.h>

#include <core/log.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        // The value an acknowledged ImGui texture is given: any value but
        // ImTextureID_Invalid, since nothing samples it.
        constexpr ImTextureID acknowledged_texture = 1;

        struct d3d12_overlay_renderer final : overlay_renderer
        {
            bool init() override
            {
                ImGuiIO& io = ImGui::GetIO();
                io.BackendRendererName = "alphaengine_d3d12";
                io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
                m_live = true;
                LOG_WRN("d3d12: the overlay runs without drawing on this backend");
                return true;
            }

            void shutdown() override
            {
                if (!m_live)
                {
                    return;
                }
                for (ImTextureData* data : ImGui::GetPlatformIO().Textures)
                {
                    if (data->RefCount == 1)
                    {
                        data->SetTexID(ImTextureID_Invalid);
                        data->SetStatus(ImTextureStatus_Destroyed);
                    }
                }
                ImGuiIO& io = ImGui::GetIO();
                io.BackendRendererName = nullptr;
                io.BackendFlags &= ~ImGuiBackendFlags_RendererHasTextures;
                m_live = false;
            }

            void new_frame() override {}

            void render(render_pass_encoder& /*encoder*/) override
            {
                if (!m_live)
                {
                    return;
                }
                for (ImTextureData* data : ImGui::GetPlatformIO().Textures)
                {
                    switch (data->Status)
                    {
                    case ImTextureStatus_WantCreate:
                        data->SetTexID(acknowledged_texture);
                        data->SetStatus(ImTextureStatus_OK);
                        break;
                    case ImTextureStatus_WantUpdates:
                        data->SetStatus(ImTextureStatus_OK);
                        break;
                    case ImTextureStatus_WantDestroy:
                        if (data->UnusedFrames > 0)
                        {
                            data->SetTexID(ImTextureID_Invalid);
                            data->SetStatus(ImTextureStatus_Destroyed);
                        }
                        break;
                    default:
                        break;
                    }
                }
            }

            overlay_texture texture(gpu::texture handle) override
            {
                return overlay_texture{handle.id, 0, 0};
            }

            void retain_textures(std::span<const uint64_t> /*ids*/) override {}

        private:
            bool m_live{false};
        };
    } // namespace

    std::unique_ptr<overlay_renderer> d3d12_device::create_overlay_renderer()
    {
        return std::make_unique<d3d12_overlay_renderer>();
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
