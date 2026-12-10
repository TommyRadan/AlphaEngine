// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_mesh_dispatch.hpp
 * @brief The Direct3D 12 backend's mesh shader rules: when the device has
 *        them, and the launches @c DispatchMesh takes.
 *
 * A device runs mesh pipelines at shader model 6.5 with mesh shader tier 1
 * (@c D3D12_FEATURE_SHADER_MODEL, @c D3D12_FEATURE_D3D12_OPTIONS7), unless
 * it is the software adapter (WARP), which reports both but faults
 * rasterising a mesh pipeline's triangles (@ref mesh_shaders_supported); a
 * launch names at most 65535 workgroups along each axis and 2^22 in all,
 * and a launch past either removes the device, so the backend drops it
 * instead. An indirect launch is three uint32s, the shape of
 * @c D3D12_DISPATCH_MESH_ARGUMENTS. The rules run without a device and are
 * unit-tested on every platform.
 */

#pragma once

#include <cstdint>

namespace rendering_engine::gpu::backend::d3d12
{
    /** @brief The shader model mesh and amplification shaders need, as @c D3D_SHADER_MODEL_6_5. */
    constexpr uint32_t mesh_shader_model = 0x65;

    /** @brief The first mesh shader tier, as @c D3D12_MESH_SHADER_TIER_1. */
    constexpr uint32_t mesh_shader_tier_1 = 10;

    /** @brief The most workgroups a launch names along one axis. */
    constexpr uint32_t max_mesh_dispatch_dimension = 65535;

    /** @brief The most workgroups a launch names in all. */
    constexpr uint64_t max_mesh_dispatch_groups = uint64_t{1} << 22;

    /** @brief The bytes of one indirect launch, as @c D3D12_DISPATCH_MESH_ARGUMENTS. */
    constexpr uint32_t mesh_dispatch_arguments_size = 12;

    /**
     * @brief Whether a device whose highest shader model is
     *        @p highest_shader_model (as @c D3D_SHADER_MODEL) and whose mesh
     *        shader tier is @p mesh_shader_tier (as @c D3D12_MESH_SHADER_TIER)
     *        runs mesh pipelines; never the software adapter
     *        (@p software_adapter).
     *
     * WARP reports mesh shader tier 1, but removes the device
     * ("plug-and-play stop") once a mesh pipeline's triangles cover pixels:
     * with the stage's counts and indices clamped to its declared outputs as
     * without, and launched with @c DispatchMesh as through
     * @c ExecuteIndirect. With GPU-based validation it faults compiling the
     * pixel shader behind the mesh stage instead. Its draws take the vertex
     * pipelines.
     */
    bool
    mesh_shaders_supported(uint32_t highest_shader_model, uint32_t mesh_shader_tier, bool software_adapter) noexcept;

    /** @brief Whether a launch of @p x by @p y by @p z workgroups is one @c DispatchMesh takes. */
    bool mesh_dispatch_fits(uint32_t x, uint32_t y, uint32_t z) noexcept;

    /**
     * @brief The byte stride of a command signature for indirect launches
     *        @p stride bytes apart: @p stride, but at least one launch's
     *        arguments.
     */
    uint32_t mesh_dispatch_stride(uint32_t stride) noexcept;
} // namespace rendering_engine::gpu::backend::d3d12
