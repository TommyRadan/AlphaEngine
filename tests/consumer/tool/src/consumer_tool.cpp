// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file consumer_tool.cpp
 * @brief The consumer tool: a @c runtime::tool built against the tools API (@c AlphaEngine::tools) that counts the
 *        frames it sees, keeps the game in play and logs what it saw at shutdown.
 */

#include "consumer_tool.hpp"

#include <app/application.hpp>
#include <core/log.hpp>
#include <core/time.hpp>
#include <runtime/tool.hpp>

#if defined(ALPHAENGINE_HAS_IMGUI)
#include <imgui.h>
#endif

#include <cstddef>
#include <memory>

namespace
{
    /** @brief Counts the frames between its @c init and @c shutdown. */
    struct frame_counter final : runtime::tool
    {
        void init(runtime::tool_context& context) override
        {
            m_context = &context;
            context.set_play_mode(runtime::play_mode::play);
#if defined(ALPHAENGINE_HAS_IMGUI)
            LOG_INF("Consumer tool up, with ImGui %s", ImGui::GetVersion());
#else
            LOG_INF("Consumer tool up");
#endif
        }

        void begin_frame() override
        {
            ++m_frames;
        }

        void shutdown() override
        {
            LOG_INF("Consumer tool saw %zu frames in %s mode",
                    m_frames,
                    runtime::play_mode_name(m_context->get_play_mode()));
        }

    private:
        runtime::tool_context* m_context{nullptr};
        std::size_t m_frames{0};
    };
} // namespace

namespace consumer
{
    void add_tool(app::application& application)
    {
        application.add_tool([] { return std::make_unique<frame_counter>(); });
    }

    bool self_test()
    {
        core::time clock;
        runtime::play_state state{clock};
        state.set_mode(runtime::play_mode::edit);
        const bool editing = state.mode() == runtime::play_mode::edit && clock.is_paused();
        state.set_mode(runtime::play_mode::play);
        return editing && state.mode() == runtime::play_mode::play && !clock.is_paused();
    }
} // namespace consumer
