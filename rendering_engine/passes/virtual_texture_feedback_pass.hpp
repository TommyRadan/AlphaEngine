// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    class virtual_texture_system;
    class virtual_texture;

    /**
     * @brief Tells the virtual texture system which pages the frame needs
     *        (see resources/virtual_texture.hpp).
     *
     * For the primary view it draws every scene draw whose material binds a
     * virtual texture's page table (@ref virtual_texture_system::find) into
     * an RGBA8 target @c virtual_texturing_settings::feedback_divisor times
     * smaller than the view, across and down, with a depth buffer of its
     * own, so only the nearest surface of each pixel asks: each pixel holds
     * the page its texture coordinate needs at the level its footprint asks
     * for at the view's resolution (@c shaders/passes/virtual_texture_feedback.hlsl,
     * @ref encode_virtual_feedback). The draw is offset by a sub-pixel jitter
     * that cycles over sixteen frames, so the small target covers the view's
     * pixels in turn. The target is copied into a read-back buffer of the
     * frame slot, which the frame that next has the slot reads, once the
     * device has waited for it, and hands the system in its @ref prepare
     * with the frame's update (@ref virtual_texture_system::update), whether
     * or not any draw samples a virtual texture this frame.
     *
     * Only placed, non-instanced draws are drawn (an instanced or indirect
     * draw asks nothing), through their geometry's position and first
     * texture coordinate (the vertex formats that have one keep it right
     * after the position), placed by their draw record.
     *
     * Its depth is a view's: reversed, near 1 and far 0, cleared to 0 and
     * tested with @ref view_depth_compare (view_depth.hpp).
     */
    class virtual_texture_feedback_pass final : public pass
    {
    public:
        virtual_texture_feedback_pass(gpu::device& device, virtual_texture_system& system);
        ~virtual_texture_feedback_pass() override;

        virtual_texture_feedback_pass(const virtual_texture_feedback_pass&) = delete;
        virtual_texture_feedback_pass& operator=(const virtual_texture_feedback_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return "virtual_texture_feedback";
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.side_effects();
        }

    private:
        struct readback_slot
        {
            gpu::buffer buffer{};
            std::size_t capacity{0};
            uint32_t width{0};
            uint32_t height{0};
            bool written{false};
        };

        bool ensure_pipeline();
        bool ensure_target(uint32_t width, uint32_t height);
        void release_target();

        gpu::device* m_device{nullptr};
        virtual_texture_system* m_system{nullptr};

        gpu::shader_module m_vertex{};
        gpu::shader_module m_fragment{};
        gpu::bind_group_layout m_view_layout{};
        gpu::bind_group_layout m_draw_layout{};
        gpu::bind_group m_view_group{};
        gpu::pipeline m_pipeline{};
        bool m_pipeline_failed{false};

        gpu::texture m_color{};
        gpu::render_target m_target{};
        uint32_t m_width{0};
        uint32_t m_height{0};

        std::vector<readback_slot> m_readback;
        std::vector<std::uint32_t> m_texels;
        // The virtual texture each material drawn this frame binds, or
        // null; rebuilt every frame.
        std::unordered_map<const void*, const virtual_texture*> m_materials;
        // Whether this frame's prepare chose to draw.
        bool m_active{false};
        uint64_t m_updated_frame{~uint64_t{0}};
    };
} // namespace rendering_engine
