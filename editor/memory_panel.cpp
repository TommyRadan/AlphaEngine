// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file memory_panel.cpp
 * @brief The Memory panel: device memory by category against the heaps'
 *        budgets, the texture streamer against its budget, and CPU memory
 *        by subsystem.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>

#include <imgui.h>

#include <core/memory_tracking.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/texture_streamer.hpp>
#include <runtime/engine.hpp>

namespace editor
{
    namespace
    {
        constexpr double mib = 1024.0 * 1024.0;

        double to_mib(std::uint64_t bytes)
        {
            return static_cast<double>(bytes) / mib;
        }

        void category_row(const char* name, std::uint64_t bytes, std::uint64_t total)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(name);
            ImGui::TableNextColumn();
            ImGui::Text("%.2f MiB", to_mib(bytes));
            ImGui::TableNextColumn();
            ImGui::ProgressBar(total > 0 ? static_cast<float>(static_cast<double>(bytes) / static_cast<double>(total))
                                         : 0.0f,
                               ImVec2(-1.0f, 0.0f),
                               "");
        }

        // The device's memory: each heap's use against its budget, then
        // what the engine holds by category, each as a share of the total.
        void draw_gpu_memory(const rendering_engine::gpu::memory_usage& memory)
        {
            ImGui::SeparatorText("GPU heaps");
            ImGui::TextDisabled(memory.driver_budget ? "budget from the driver (VK_EXT_memory_budget)"
                                                     : "budget estimated from the heap sizes");
            for (std::uint32_t i = 0; i < memory.heap_count; ++i)
            {
                const rendering_engine::gpu::memory_heap_budget& heap = memory.heaps[i];
                const float fraction =
                    heap.budget > 0
                        ? static_cast<float>(static_cast<double>(heap.usage) / static_cast<double>(heap.budget))
                        : 0.0f;
                char overlay[96];
                std::snprintf(overlay,
                              sizeof(overlay),
                              "%.1f / %.1f MiB (heap %.0f MiB)",
                              to_mib(heap.usage),
                              to_mib(heap.budget),
                              to_mib(heap.size));
                ImGui::Text("Heap %u%s", i, heap.device_local ? " (device-local)" : "");
                ImGui::ProgressBar(fraction, ImVec2(-1.0f, 0.0f), overlay);
            }

            ImGui::SeparatorText("GPU by category");
            const std::uint64_t total = memory.render_target_bytes + memory.heap_bytes + memory.texture_bytes +
                                        memory.mesh_bytes + memory.buffer_bytes;
            if (ImGui::BeginTable("gpu_categories", 3, ImGuiTableFlags_SizingStretchProp))
            {
                category_row("Textures", memory.texture_bytes, total);
                category_row("Meshes", memory.mesh_bytes, total);
                category_row("Render targets", memory.render_target_bytes, total);
                category_row("Transient heaps", memory.heap_bytes, total);
                category_row("Buffers", memory.buffer_bytes, total);
                ImGui::EndTable();
            }
            ImGui::Text("Total: %.2f MiB", to_mib(total));
        }

        // The texture streamer: its resident levels against the budget, what
        // the demand asks for, and this frame's reads and uploads.
        void draw_streaming(const rendering_engine::streaming_stats& stats)
        {
            ImGui::SeparatorText("Texture streaming");
            if (stats.textures == 0)
            {
                ImGui::TextDisabled("no streamed textures");
                return;
            }
            char overlay[96];
            std::snprintf(
                overlay, sizeof(overlay), "%.2f / %.2f MiB", to_mib(stats.resident_bytes), to_mib(stats.budget_bytes));
            ImGui::ProgressBar(stats.budget_bytes > 0 ? static_cast<float>(static_cast<double>(stats.resident_bytes) /
                                                                           static_cast<double>(stats.budget_bytes))
                                                      : 0.0f,
                               ImVec2(-1.0f, 0.0f),
                               overlay);
            ImGui::Text("%zu textures, %.2f MiB wanted before the budget", stats.textures, to_mib(stats.wanted_bytes));
            ImGui::Text("%zu reads in flight, %.2f MiB uploaded this frame, %.1f MiB read in all",
                        stats.pending_reads,
                        to_mib(stats.uploaded_bytes),
                        to_mib(stats.read_bytes_total));
        }

        // The CPU memory each subsystem reports through core::memory, with
        // its peak since start-up or the last reset.
        void draw_cpu_memory()
        {
            ImGui::SeparatorText("CPU by subsystem");
            const auto stats = core::memory::all_stats();
            if (ImGui::BeginTable("cpu_tags", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
            {
                ImGui::TableSetupColumn("Subsystem");
                ImGui::TableSetupColumn("Live");
                ImGui::TableSetupColumn("Peak");
                ImGui::TableSetupColumn("Allocations");
                ImGui::TableHeadersRow();
                std::int64_t total = 0;
                for (std::size_t i = 0; i < stats.size(); ++i)
                {
                    const core::memory::tag_stats& tag = stats[i];
                    total += tag.bytes;
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    const auto name = core::memory::tag_name(static_cast<core::memory::tag>(i));
                    ImGui::TextUnformatted(name.data(), name.data() + name.size());
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f MiB", static_cast<double>(tag.bytes) / mib);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f MiB", static_cast<double>(tag.peak_bytes) / mib);
                    ImGui::TableNextColumn();
                    ImGui::Text("%lld", static_cast<long long>(tag.allocations));
                }
                ImGui::EndTable();
                ImGui::Text("Tracked total: %.2f MiB", static_cast<double>(total) / mib);
            }
            if (ImGui::Button("Reset peaks"))
            {
                core::memory::reset_peaks();
            }
        }
    } // namespace

    void editor_layer::draw_memory_window()
    {
        if (!m_show.memory)
        {
            return;
        }
        if (ImGui::Begin("Memory", &m_show.memory))
        {
            draw_gpu_memory(m_engine->gpu->memory_stats());
            draw_streaming(m_engine->assets->streaming());
            draw_cpu_memory();
        }
        ImGui::End();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
