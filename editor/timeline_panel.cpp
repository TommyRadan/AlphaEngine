// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file timeline_panel.cpp
 * @brief The CPU Timeline panel: the CPU profiler's zones of the last complete frames, one row per thread with
 *        nested zones stacked under their parents, recording control and a Chrome-trace export.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

#include <imgui.h>

#include <core/hash.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <platform/platform.hpp>

namespace editor
{
    namespace
    {
        constexpr float k_lane_height = 18.0f;
        constexpr float k_label_width = 90.0f;

        // A stable colour per zone name, so a zone keeps its colour from frame to frame.
        ImU32 zone_color(const char* name)
        {
            const std::uint64_t hash = core::fnv1a_64(name != nullptr ? name : "");
            const float hue = static_cast<float>(hash % 360) / 360.0f;
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            ImGui::ColorConvertHSVtoRGB(hue, 0.45f, 0.75f, r, g, b);
            return ImGui::GetColorU32(ImVec4{r, g, b, 1.0f});
        }

        // Where an export goes: a timestamped file in the per-user preference directory.
        std::filesystem::path export_path()
        {
            const std::time_t now = std::time(nullptr);
            std::tm local{};
            char stamp[32] = "now";
            if (core::os::local_time(now, local))
            {
                std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);
            }
            return platform::pref_path("AlphaEngine", "AlphaEngine") / ("cpu-trace-" + std::string{stamp} + ".json");
        }

        // One thread's row: a lane per nesting depth, its zones clipped to [begin_ns, end_ns).
        void draw_thread_row(ImDrawList& draw,
                             const core::profiler::thread_capture& thread,
                             std::uint64_t begin_ns,
                             std::uint64_t end_ns,
                             ImVec2 origin,
                             float width)
        {
            const double span = static_cast<double>(end_ns - begin_ns);
            const float scale = static_cast<float>(static_cast<double>(width) / span);
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            for (const core::profiler::zone_record& zone : thread.zones)
            {
                if (zone.end_ns <= begin_ns || zone.begin_ns >= end_ns)
                {
                    continue;
                }
                const std::uint64_t from = std::max(zone.begin_ns, begin_ns);
                const std::uint64_t to = std::min(zone.end_ns, end_ns);
                const float x0 = origin.x + static_cast<float>(from - begin_ns) * scale;
                // At least a pixel wide, so a short zone still shows.
                const float x1 = std::max(origin.x + static_cast<float>(to - begin_ns) * scale, x0 + 1.0f);
                const float y0 = origin.y + static_cast<float>(zone.depth) * k_lane_height;
                const float y1 = y0 + k_lane_height - 1.0f;
                draw.AddRectFilled(ImVec2{x0, y0}, ImVec2{x1, y1}, zone_color(zone.name));
                const char* name = zone.name != nullptr ? zone.name : "(unnamed)";
                if (x1 - x0 > ImGui::CalcTextSize(name).x + 4.0f)
                {
                    draw.PushClipRect(ImVec2{x0, y0}, ImVec2{x1, y1}, true);
                    draw.AddText(ImVec2{x0 + 2.0f, y0 + 2.0f}, IM_COL32(15, 15, 15, 255), name);
                    draw.PopClipRect();
                }
                if (mouse.x >= x0 && mouse.x < x1 && mouse.y >= y0 && mouse.y < y1 && ImGui::IsWindowHovered())
                {
                    ImGui::SetTooltip("%s\n%.3f ms\non %s",
                                      name,
                                      static_cast<double>(zone.end_ns - zone.begin_ns) / 1.0e6,
                                      thread.name.c_str());
                }
            }
        }
    } // namespace

    // The CPU profiler's timeline. It shows the frames between the last
    // markers the profiler kept, so a frame appears once it is complete,
    // and stays put while recording is paused.
    void editor_layer::draw_timeline_window()
    {
        if (!m_show.timeline)
        {
            return;
        }

        ImGui::SetNextWindowSize(ImVec2{720.0f, 320.0f}, ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("CPU Timeline", &m_show.timeline))
        {
            ImGui::End();
            return;
        }

#if !defined(ALPHAENGINE_PROFILING)
        ImGui::TextDisabled("this build records no profiler zones (ALPHAENGINE_PROFILER)");
#endif
        bool recording = core::profiler::recording();
        if (ImGui::Checkbox("Record", &recording))
        {
            core::profiler::set_recording(recording);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderInt("Frames", &m_timeline.frames_shown, 1, timeline_state::max_frames_shown);
        ImGui::SameLine();
        if (ImGui::Button("Export trace"))
        {
            const std::filesystem::path path = export_path();
            m_timeline.export_message = core::profiler::write_chrome_trace(core::profiler::snapshot(), path)
                                            ? "wrote " + core::os::path_to_utf8(path)
                                            : "could not write " + core::os::path_to_utf8(path);
        }
        if (!m_timeline.export_message.empty())
        {
            ImGui::TextDisabled("%s", m_timeline.export_message.c_str());
        }

        // The last frames_shown complete frames lie between the oldest and the newest of these markers.
        const std::vector<core::profiler::frame_marker> markers =
            core::profiler::recent_frames(static_cast<std::size_t>(m_timeline.frames_shown) + 1);
        if (markers.size() < 2)
        {
            ImGui::TextDisabled("no complete frame recorded yet");
            ImGui::End();
            return;
        }
        const std::uint64_t begin_ns = markers.front().time_ns;
        const std::uint64_t end_ns = markers.back().time_ns;
        const core::profiler::capture recorded = core::profiler::snapshot(begin_ns);
        ImGui::Text("frames %llu-%llu: %.2f ms",
                    static_cast<unsigned long long>(markers.front().number),
                    static_cast<unsigned long long>(markers.back().number - 1),
                    static_cast<double>(end_ns - begin_ns) / 1.0e6);

        if (ImGui::BeginChild("timeline", ImVec2{0.0f, 0.0f}, ImGuiChildFlags_Borders))
        {
            ImDrawList& draw = *ImGui::GetWindowDrawList();
            const float width = std::max(ImGui::GetContentRegionAvail().x - k_label_width, 50.0f);
            ImVec2 cursor = ImGui::GetCursorScreenPos();

            // The frame boundaries, as faint lines down every row.
            const float top = cursor.y;
            for (const core::profiler::thread_capture& thread : recorded.threads)
            {
                std::uint32_t depth = 0;
                bool any = false;
                for (const core::profiler::zone_record& zone : thread.zones)
                {
                    if (zone.begin_ns < end_ns)
                    {
                        depth = std::max(depth, zone.depth);
                        any = true;
                    }
                }
                if (!any)
                {
                    continue;
                }
                const float height = static_cast<float>(depth + 1) * k_lane_height;
                draw.AddText(ImVec2{cursor.x, cursor.y + 2.0f}, ImGui::GetColorU32(ImGuiCol_Text), thread.name.c_str());
                draw_thread_row(draw, thread, begin_ns, end_ns, ImVec2{cursor.x + k_label_width, cursor.y}, width);
                cursor.y += height + 4.0f;
                draw.AddLine(ImVec2{cursor.x, cursor.y - 2.0f},
                             ImVec2{cursor.x + k_label_width + width, cursor.y - 2.0f},
                             ImGui::GetColorU32(ImGuiCol_Separator));
            }
            const double span = static_cast<double>(end_ns - begin_ns);
            for (const core::profiler::frame_marker& marker : markers)
            {
                const float x = cursor.x + k_label_width +
                                static_cast<float>(static_cast<double>(marker.time_ns - begin_ns) / span) * width;
                draw.AddLine(ImVec2{x, top}, ImVec2{x, cursor.y}, ImGui::GetColorU32(ImGuiCol_PlotLines));
            }
            ImGui::Dummy(ImVec2{k_label_width + width, cursor.y - top});
        }
        ImGui::EndChild();
        ImGui::End();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
