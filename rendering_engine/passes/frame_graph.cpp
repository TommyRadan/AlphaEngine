// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/frame_graph.hpp>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace rendering_engine
{
    namespace
    {
        bool reads(resource_access access) noexcept
        {
            return access == resource_access::read || access == resource_access::read_optional;
        }

        // Whether @p declared reads @p resource in order (required or optional).
        bool reads_resource(const pass_io_builder& declared, std::string_view resource)
        {
            return std::any_of(declared.uses().begin(),
                               declared.uses().end(),
                               [&](const resource_use& use) { return reads(use.access) && use.name == resource; });
        }

        // The passes whose effects reach the frame's output on their own.
        bool is_root(const graph_pass& p, const std::unordered_set<std::string_view>& imported)
        {
            if (p.declared == nullptr || p.declared->uses().empty() || p.declared->has_side_effects())
            {
                return true;
            }
            return std::any_of(p.declared->uses().begin(),
                               p.declared->uses().end(),
                               [&](const resource_use& use)
                               { return use.access == resource_access::write && imported.count(use.name) != 0; });
        }

        // One walk back over the list: which passes are kept, given which
        // were kept by the previous walk (for the unordered reads).
        std::vector<bool> keep_walk(std::span<const graph_pass> passes,
                                    const std::unordered_set<std::string_view>& imported,
                                    const std::vector<bool>& previous)
        {
            // Every resource a kept pass reads unordered, with the readers.
            std::unordered_map<std::string_view, std::vector<size_t>> unordered;
            for (size_t i = 0; i < passes.size(); ++i)
            {
                if (!previous[i] || passes[i].declared == nullptr)
                {
                    continue;
                }
                for (const resource_use& use : passes[i].declared->uses())
                {
                    if (use.access == resource_access::read_unordered)
                    {
                        unordered[use.name].push_back(i);
                    }
                }
            }

            std::vector<bool> kept(passes.size(), false);
            std::unordered_set<std::string_view> needed;
            for (size_t i = passes.size(); i-- > 0;)
            {
                const graph_pass& p = passes[i];
                if (!p.enabled)
                {
                    continue;
                }
                bool keep = is_root(p, imported);
                for (size_t u = 0; !keep && u < p.declared->uses().size(); ++u)
                {
                    const resource_use& use = p.declared->uses()[u];
                    if (use.access != resource_access::write)
                    {
                        continue;
                    }
                    if (needed.count(use.name) != 0)
                    {
                        keep = true;
                    }
                    else if (const auto it = unordered.find(use.name); it != unordered.end())
                    {
                        keep = std::any_of(
                            it->second.begin(), it->second.end(), [i](size_t reader) { return reader != i; });
                    }
                }
                if (!keep)
                {
                    continue;
                }
                kept[i] = true;
                if (p.declared == nullptr)
                {
                    continue;
                }
                // What it writes without reading is produced here: the
                // passes before it need not produce it for the passes after.
                for (const resource_use& use : p.declared->uses())
                {
                    if (use.access == resource_access::write && !reads_resource(*p.declared, use.name))
                    {
                        needed.erase(use.name);
                    }
                }
                for (const resource_use& use : p.declared->uses())
                {
                    if (reads(use.access))
                    {
                        needed.insert(use.name);
                    }
                }
            }
            return kept;
        }

        const char* state_name(gpu::resource_state state)
        {
            switch (state)
            {
            case gpu::resource_state::undefined:
                return "undefined";
            case gpu::resource_state::render_target:
                return "render_target";
            case gpu::resource_state::depth_write:
                return "depth_write";
            case gpu::resource_state::depth_read:
                return "depth_read";
            case gpu::resource_state::shader_read:
                return "shader_read";
            case gpu::resource_state::storage:
                return "storage";
            case gpu::resource_state::copy_src:
                return "copy_src";
            case gpu::resource_state::copy_dst:
                return "copy_dst";
            case gpu::resource_state::present:
                return "present";
            default:
                return "buffer state";
            }
        }

        // @p text padded with spaces to @p width characters.
        std::string padded(std::string_view text, size_t width)
        {
            std::string result{text};
            if (result.size() < width)
            {
                result.append(width - result.size(), ' ');
            }
            return result;
        }

        void print_transitions(std::string& out, const std::vector<planned_transition>& transitions)
        {
            for (const planned_transition& t : transitions)
            {
                out += "      " + t.resource + ": " + state_name(t.before) + " -> " + state_name(t.after) + "\n";
            }
        }

        void append(std::vector<planned_transition>& out,
                    const std::vector<gpu::transition_batch>& batches,
                    const std::vector<std::string_view>& names)
        {
            for (const gpu::transition_batch& batch : batches)
            {
                for (const gpu::texture_transition& t : batch.textures)
                {
                    out.push_back({std::string{names[t.key]}, t.before, t.after});
                }
            }
        }
    } // namespace

    size_t compiled_graph::culled_count() const noexcept
    {
        return static_cast<size_t>(std::count(culled.begin(), culled.end(), true));
    }

    compiled_graph compile_frame_graph(std::span<const graph_pass> passes, std::span<const std::string> imported)
    {
        const std::unordered_set<std::string_view> imported_names(imported.begin(), imported.end());

        // A pass kept for an unordered read can keep further passes, so the
        // walk repeats until it keeps the same set; each walk starts from
        // the previous one's set, and the list bounds the number of walks.
        std::vector<bool> kept(passes.size(), false);
        for (size_t walk = 0; walk <= passes.size(); ++walk)
        {
            std::vector<bool> next = keep_walk(passes, imported_names, kept);
            if (next == kept)
            {
                break;
            }
            kept = std::move(next);
        }

        compiled_graph result;
        result.runs = kept;
        result.culled.resize(passes.size(), false);
        result.barriers.resize(passes.size());
        for (size_t i = 0; i < passes.size(); ++i)
        {
            result.culled[i] = passes[i].enabled && !kept[i];
        }

        // The transients the running passes create, and how long each lives.
        for (size_t i = 0; i < passes.size(); ++i)
        {
            if (!kept[i] || passes[i].declared == nullptr)
            {
                continue;
            }
            for (const resource_use& use : passes[i].declared->uses())
            {
                if (use.transient)
                {
                    result.transients.push_back({use.name, use.transient_desc, i, i});
                }
            }
        }
        // A transient lives on through the passes that read its version of
        // the name, until a pass writes the name without reading it.
        for (graph_transient& t : result.transients)
        {
            for (size_t j = t.first + 1; j < passes.size(); ++j)
            {
                if (!kept[j] || passes[j].declared == nullptr)
                {
                    continue;
                }
                bool reads_it = false;
                bool writes_it = false;
                for (const resource_use& use : passes[j].declared->uses())
                {
                    if (use.name == t.name)
                    {
                        (use.access == resource_access::write ? writes_it : reads_it) = true;
                    }
                }
                if (writes_it && !reads_it)
                {
                    break;
                }
                if (reads_it)
                {
                    t.last = j;
                }
            }
            // A read of another time's value keeps it for the whole frame.
            for (size_t j = 0; j < passes.size(); ++j)
            {
                if (!kept[j] || passes[j].declared == nullptr)
                {
                    continue;
                }
                for (const resource_use& use : passes[j].declared->uses())
                {
                    if (use.name == t.name && use.access == resource_access::read_unordered)
                    {
                        t.first = 0;
                        t.last = passes.size() - 1;
                    }
                }
            }
        }

        // The async compute passes: a running pass that asked for it and
        // depends on nothing earlier in the frame, joined by the first
        // running pass that conflicts with it.
        for (size_t k = 0; k < passes.size(); ++k)
        {
            const pass_io_builder* declared = passes[k].declared;
            if (!kept[k] || declared == nullptr || !declared->is_async_compute())
            {
                continue;
            }
            const auto& uses = declared->uses();
            const auto touches = [&](const pass_io_builder& other, bool other_writes_only)
            {
                for (const resource_use& mine : uses)
                {
                    for (const resource_use& theirs : other.uses())
                    {
                        if (mine.name != theirs.name)
                        {
                            continue;
                        }
                        const bool mine_writes = mine.access == resource_access::write;
                        const bool theirs_writes = theirs.access == resource_access::write;
                        if (other_writes_only ? theirs_writes && !mine_writes : mine_writes || theirs_writes)
                        {
                            return true;
                        }
                    }
                }
                return false;
            };
            bool independent =
                std::none_of(uses.begin(),
                             uses.end(),
                             [](const resource_use& use) { return use.access == resource_access::read_unordered; });
            // A pass that declares nothing may touch anything: before this
            // one it may produce what it reads, after it it joins it.
            const auto opaque = [&](size_t j)
            { return passes[j].declared == nullptr || passes[j].declared->uses().empty(); };
            for (size_t j = 0; independent && j < k; ++j)
            {
                // An earlier pass writing what this one reads.
                independent = !(kept[j] && (opaque(j) || touches(*passes[j].declared, true)));
            }
            if (!independent)
            {
                continue;
            }
            graph_async_pass scheduled{k, graph_async_pass::no_join};
            for (size_t j = k + 1; j < passes.size(); ++j)
            {
                if (kept[j] && (opaque(j) || touches(*passes[j].declared, false)))
                {
                    scheduled.join = j;
                    break;
                }
            }
            result.async_passes.push_back(scheduled);
        }

        // The barrier plan: one tracker key per declared resource, every
        // resource sampled and resting in shader_read, as the backend's
        // textures are.
        constexpr gpu::texture_track_desc desc{
            1, 1, gpu::resource_state::shader_read, gpu::resource_state::shader_read};
        std::vector<std::string_view> names;
        std::unordered_map<std::string_view, uint64_t> keys;
        gpu::resource_state_tracker tracker;
        for (size_t i = 0; i < passes.size(); ++i)
        {
            if (!kept[i] || passes[i].declared == nullptr)
            {
                continue;
            }
            for (const resource_use& use : passes[i].declared->uses())
            {
                if (use.state == gpu::resource_state::undefined)
                {
                    continue;
                }
                auto [it, inserted] = keys.try_emplace(use.name, names.size());
                if (inserted)
                {
                    names.push_back(use.name);
                }
                tracker.use_texture(it->second, desc, {}, use.state);
                tracker.hold_texture(it->second, desc, {});
            }
            tracker.rest_all();
            append(result.barriers[i], tracker.take(), names);
        }
        tracker.rest_all();
        append(result.final_barrier, tracker.take(), names);
        return result;
    }

    std::string format_frame_graph(const compiled_graph& graph,
                                   std::span<const std::string> pass_names,
                                   std::span<const transient_placement> placements)
    {
        const size_t count = std::min(pass_names.size(), graph.runs.size());
        const auto runs = static_cast<size_t>(std::count(graph.runs.begin(), graph.runs.begin() + count, true));
        const size_t culled = graph.culled_count();
        std::string out = "frame graph: " + std::to_string(count) + " passes, " + std::to_string(runs) + " run, " +
                          std::to_string(culled) + " culled, " + std::to_string(count - runs - culled) + " disabled\n";
        const auto pass_name = [&](size_t index) -> std::string_view
        { return index < count ? std::string_view{pass_names[index]} : std::string_view{"?"}; };
        for (size_t i = 0; i < count; ++i)
        {
            const std::string index = std::to_string(i);
            out += "  " + padded("", 2 - std::min<size_t>(index.size(), 2)) + index + " " + padded(pass_names[i], 18) +
                   " " + (graph.runs[i] ? "runs" : (graph.culled[i] ? "culled" : "disabled")) + "\n";
            print_transitions(out, graph.barriers[i]);
        }
        if (!graph.final_barrier.empty())
        {
            out += "  end of frame\n";
            print_transitions(out, graph.final_barrier);
        }
        out += "transients: " + std::to_string(graph.transients.size()) + "\n";
        for (const graph_transient& t : graph.transients)
        {
            out += "  " + padded(t.name, 24) + " " + std::string{pass_name(t.first)} + " .. " +
                   std::string{pass_name(t.last)};
            const auto placed = std::find_if(
                placements.begin(), placements.end(), [&](const transient_placement& p) { return p.name == t.name; });
            if (placed != placements.end())
            {
                out += ", " + std::to_string(placed->width) + "x" + std::to_string(placed->height) + ", heap " +
                       std::to_string(placed->heap) + " at " + std::to_string(placed->offset) + ", " +
                       std::to_string(placed->size) + " bytes";
            }
            out += '\n';
        }
        return out;
    }
} // namespace rendering_engine
