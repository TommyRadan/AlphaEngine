// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_overlay_renderer.hpp>

#if defined(ALPHAENGINE_HAS_IMGUI)
#include <imgui.h>
#endif

#include <core/log.hpp>

namespace rendering_engine::gpu::backend::metal
{
#if defined(ALPHAENGINE_HAS_IMGUI)
    namespace
    {
        // The id every texture ImGui asks for is given: there is nothing
        // behind it.
        constexpr ImTextureID k_texture_id = 1;

        class mtl_overlay_renderer final : public overlay_renderer
        {
        public:
            bool init() override
            {
                ImGuiIO& io = ImGui::GetIO();
                io.BackendRendererName = "alpha_metal";
                io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
                LOG_INF("metal: the ImGui overlay runs without being drawn");
                return true;
            }

            void shutdown() override
            {
                for (ImTextureData* texture : ImGui::GetPlatformIO().Textures)
                {
                    if (texture->Status != ImTextureStatus_Destroyed)
                    {
                        texture->SetTexID(ImTextureID_Invalid);
                        texture->SetStatus(ImTextureStatus_Destroyed);
                    }
                }
                ImGuiIO& io = ImGui::GetIO();
                io.BackendRendererName = nullptr;
                io.BackendFlags &= ~ImGuiBackendFlags_RendererHasTextures;
            }

            void new_frame() override
            {
                for (ImTextureData* texture : ImGui::GetPlatformIO().Textures)
                {
                    switch (texture->Status)
                    {
                    case ImTextureStatus_WantCreate:
                    case ImTextureStatus_WantUpdates:
                        texture->SetTexID(k_texture_id);
                        texture->SetStatus(ImTextureStatus_OK);
                        break;
                    case ImTextureStatus_WantDestroy:
                        if (texture->UnusedFrames > 0)
                        {
                            texture->SetTexID(ImTextureID_Invalid);
                            texture->SetStatus(ImTextureStatus_Destroyed);
                        }
                        break;
                    case ImTextureStatus_OK:
                    case ImTextureStatus_Destroyed:
                        break;
                    }
                }
            }

            void render(render_pass_encoder& /*encoder*/) override {}

            overlay_texture texture(gpu::texture /*handle*/) override
            {
                return {};
            }

            void retain_textures(std::span<const uint64_t> /*ids*/) override {}
        };
    } // namespace

    std::unique_ptr<overlay_renderer> make_overlay_renderer()
    {
        return std::make_unique<mtl_overlay_renderer>();
    }
#else
    std::unique_ptr<overlay_renderer> make_overlay_renderer()
    {
        return nullptr;
    }
#endif
} // namespace rendering_engine::gpu::backend::metal
