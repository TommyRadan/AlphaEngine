// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file overlay_renderer.hpp
 * @brief @c gpu::overlay_renderer — the GPU half of a Dear ImGui overlay.
 *
 * Dear ImGui builds its frame on the CPU and hands the result to a
 * renderer backend; this is the interface every GPU backend implements
 * for that half, so the code that owns the ImGui context never names a
 * backend type. The implementation draws the current ImGui context's
 * draw data, so nothing in this header depends on ImGui. Created through
 * @ref device::create_overlay_renderer, and only in builds that link
 * ImGui.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine::gpu
{
    struct render_pass_encoder;

    /**
     * @brief A texture as the overlay draws it: the id ImGui's image
     *        widgets take (an @c ImTextureID; 0 when the texture cannot
     *        be shown) and its size in texels.
     */
    struct overlay_texture
    {
        uint64_t id{0};
        uint32_t width{0};
        uint32_t height{0};
    };

    /**
     * @brief The Dear ImGui context an overlay renderer draws, and the
     *        allocator that context's memory comes from, as the code that
     *        owns the context sees them: @c ImGui::GetCurrentContext() and
     *        @c ImGui::GetAllocatorFunctions() of the ImGui it links.
     *
     * The GPU backends' ImGui renderers live in the engine, and with the
     * shared engine (@c ALPHAENGINE_SHARED) the engine's library holds a
     * copy of ImGui apart from the one a tool links, with a current
     * context of its own. The renderer makes this context, and its
     * allocator, current in the engine's copy before each of its calls
     * (@c ImGui::SetCurrentContext, @c ImGui::SetAllocatorFunctions), as
     * ImGui prescribes for a context used across a library boundary; with
     * the static engine both are the tool's already. Every member is null
     * by default, which leaves the engine's current context as it is.
     * Nothing here depends on ImGui: the members carry ImGui's types as
     * the pointers they are.
     */
    struct overlay_context
    {
        /** @brief The @c ImGuiContext the overlay draws. */
        void* imgui_context{nullptr};
        /** @brief @c ImGuiMemAllocFunc of the context's allocator. */
        void* (*alloc_func)(std::size_t size, void* user_data){nullptr};
        /** @brief @c ImGuiMemFreeFunc of the context's allocator. */
        void (*free_func)(void* pointer, void* user_data){nullptr};
        /** @brief The user data both allocator functions are handed. */
        void* allocator_user_data{nullptr};
    };

    /**
     * @brief Draws a Dear ImGui context's frames into the swapchain pass.
     *
     * The frame is split in two: @ref new_frame opens it before
     * @c ImGui::NewFrame, and once @c ImGui::Render has built the draw
     * data, @ref render records it into the swapchain render pass the
     * debug pass has open. The renderer rebuilds whatever it baked
     * against that pass (the Vulkan pipeline) when the pass it is handed
     * changes, as it does when the swapchain is rebuilt. Each call first
     * makes the @ref overlay_context it was given current (see
     * @ref set_context), then runs the backend's implementation, the
     * protected @c do_ hook of the same name. Main-thread only.
     */
    struct ALPHA_API overlay_renderer
    {
    public:
        // Out-of-line virtual destructor: pins the vtable and typeinfo
        // to @c overlay_renderer.cpp.
        virtual ~overlay_renderer();

        /**
         * @brief The ImGui context, and its allocator, every later call
         *        draws with; call before @ref init. Without one the
         *        renderer draws the engine's current context.
         */
        void set_context(const overlay_context& context) noexcept
        {
            m_context = context;
        }

        /** @brief The context given to @ref set_context. */
        const overlay_context& context() const noexcept
        {
            return m_context;
        }

        /**
         * @brief Brings the renderer up on its device for its ImGui
         *        context, against the swapchain render pass the debug pass
         *        begins. Returns false, with the reason logged, when it
         *        could not; nothing needs shutting down then.
         */
        bool init();

        /**
         * @brief Releases every GPU resource the renderer holds, once the
         *        device has retired every frame that could still read
         *        them. Call before the ImGui context is destroyed.
         */
        void shutdown();

        /** @brief Opens an overlay frame; call before @c ImGui::NewFrame. */
        void new_frame();

        /**
         * @brief Records the draw data of the frame opened by the last
         *        @ref new_frame into @p encoder, the swapchain render pass
         *        the debug pass has open, once.
         *
         * Records nothing when no frame was opened since the last call,
         * or when @p encoder's pass is not open (no swapchain image this
         * frame).
         */
        void render(render_pass_encoder& encoder);

        /**
         * @brief @p handle as ImGui's image widgets draw it, registered on
         *        first use and kept until @ref retain_textures drops it.
         *        A texture that is recreated (a resize) is registered
         *        again. Returns a zero id for a handle that names no live
         *        texture.
         */
        overlay_texture texture(gpu::texture handle);

        /**
         * @brief Drops the registration of every texture whose handle id
         *        is not in @p ids. A frame still in flight may draw a
         *        dropped one, so the release waits for that frame.
         */
        void retain_textures(std::span<const uint64_t> ids);

    protected:
        /**
         * @brief Makes @p context current in the engine's ImGui (see
         *        @ref overlay_context), for an ImGui call the backend makes
         *        outside the calls above (a release it deferred).
         */
        static void bind_context(const overlay_context& context) noexcept;

        /** @brief The backend's @ref init. */
        virtual bool do_init() = 0;

        /** @brief The backend's @ref shutdown. */
        virtual void do_shutdown() = 0;

        /** @brief The backend's @ref new_frame. */
        virtual void do_new_frame() = 0;

        /** @brief The backend's @ref render. */
        virtual void do_render(render_pass_encoder& encoder) = 0;

        /** @brief The backend's @ref texture. */
        virtual overlay_texture do_texture(gpu::texture handle) = 0;

        /** @brief The backend's @ref retain_textures. */
        virtual void do_retain_textures(std::span<const uint64_t> ids) = 0;

    private:
        overlay_context m_context{};
    };
} // namespace rendering_engine::gpu
