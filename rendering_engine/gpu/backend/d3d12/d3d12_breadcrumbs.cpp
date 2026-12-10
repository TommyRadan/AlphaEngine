// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/d3d12/d3d12_breadcrumbs.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        // D3D12_AUTO_BREADCRUMB_OP, by value.
        constexpr std::array<std::string_view, 49> operation_names = {
            "SetMarker",
            "BeginEvent",
            "EndEvent",
            "DrawInstanced",
            "DrawIndexedInstanced",
            "ExecuteIndirect",
            "Dispatch",
            "CopyBufferRegion",
            "CopyTextureRegion",
            "CopyResource",
            "CopyTiles",
            "ResolveSubresource",
            "ClearRenderTargetView",
            "ClearUnorderedAccessView",
            "ClearDepthStencilView",
            "ResourceBarrier",
            "ExecuteBundle",
            "Present",
            "ResolveQueryData",
            "BeginSubmission",
            "EndSubmission",
            "DecodeFrame",
            "ProcessFrames",
            "AtomicCopyBufferUINT",
            "AtomicCopyBufferUINT64",
            "ResolveSubresourceRegion",
            "WriteBufferImmediate",
            "DecodeFrame1",
            "SetProtectedResourceSession",
            "DecodeFrame2",
            "ProcessFrames1",
            "BuildRaytracingAccelerationStructure",
            "EmitRaytracingAccelerationStructurePostbuildInfo",
            "CopyRaytracingAccelerationStructure",
            "DispatchRays",
            "InitializeMetaCommand",
            "ExecuteMetaCommand",
            "EstimateMotion",
            "ResolveMotionVectorHeap",
            "SetPipelineState1",
            "InitializeExtensionCommand",
            "ExecuteExtensionCommand",
            "DispatchMesh",
            "EncodeFrame",
            "ResolveEncoderOutputMetadata",
            "Barrier",
            "BeginCommandList",
            "DispatchGraph",
            "SetProgram",
        };

        constexpr int32_t begin_event = 1;
        constexpr int32_t end_event = 2;

        const std::string* context_of(const breadcrumb_trail& trail, uint32_t operation)
        {
            for (const breadcrumb_context& context : trail.contexts)
            {
                if (context.operation == operation)
                {
                    return &context.text;
                }
            }
            return nullptr;
        }

        std::string quoted_or_unnamed(const std::string& name)
        {
            return name.empty() ? std::string{"an unnamed"} : "'" + name + "'";
        }
    } // namespace

    std::string breadcrumb_operation_name(int32_t op)
    {
        if (op >= 0 && static_cast<std::size_t>(op) < operation_names.size())
        {
            return std::string{operation_names[static_cast<std::size_t>(op)]};
        }
        return "operation " + std::to_string(op);
    }

    std::string breadcrumb_groups_at(const breadcrumb_trail& trail, uint32_t index)
    {
        std::vector<std::string> open;
        const auto end = std::min<std::size_t>(index, trail.operations.size());
        for (std::size_t i = 0; i < end; ++i)
        {
            if (trail.operations[i] == begin_event)
            {
                const std::string* text = context_of(trail, static_cast<uint32_t>(i));
                open.push_back(text != nullptr && !text->empty() ? *text : std::string{"?"});
            }
            else if (trail.operations[i] == end_event && !open.empty())
            {
                open.pop_back();
            }
        }
        std::string joined;
        for (const std::string& group : open)
        {
            if (!joined.empty())
            {
                joined += " / ";
            }
            joined += group;
        }
        return joined;
    }

    bool breadcrumb_trail_stopped(const breadcrumb_trail& trail) noexcept
    {
        return trail.finished > 0 && trail.finished < trail.operations.size();
    }

    std::string describe_unfinished(const breadcrumb_trail& trail)
    {
        const auto count = static_cast<uint32_t>(trail.operations.size());
        const uint32_t done = std::min(trail.finished, count);
        std::string line = quoted_or_unnamed(trail.list_name) + " command list on " +
                           quoted_or_unnamed(trail.queue_name) + " queue finished " + std::to_string(done) + " of " +
                           std::to_string(count) + " operations";
        if (done >= count)
        {
            return line;
        }
        const std::string groups = breadcrumb_groups_at(trail, done);
        if (!groups.empty())
        {
            line += ", in " + groups;
        }
        line += ": the next was " + breadcrumb_operation_name(trail.operations[done]);
        if (done > 0)
        {
            line += ", after " + breadcrumb_operation_name(trail.operations[done - 1]);
        }
        return line;
    }

    std::string describe_breadcrumb_summary(std::span<const breadcrumb_trail> trails)
    {
        if (trails.empty())
        {
            return "no command list was in flight";
        }
        std::size_t finished = 0;
        std::size_t not_started = 0;
        for (const breadcrumb_trail& trail : trails)
        {
            if (trail.finished >= trail.operations.size())
            {
                ++finished;
            }
            else if (trail.finished == 0)
            {
                ++not_started;
            }
        }
        return "breadcrumbs of " + std::to_string(trails.size()) + " command lists: " + std::to_string(finished) +
               " finished, " + std::to_string(not_started) + " not started, none stopped part way";
    }
} // namespace rendering_engine::gpu::backend::d3d12
