// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_translate.hpp
 * @brief Engine enums and states to their Direct3D 12 / DXGI
 *        counterparts.
 *
 * Internal to the backend. A depth format is created typeless so the
 * same resource takes a depth-stencil view and, read as a texture, a
 * shader-resource view of its depth plane (@ref dxgi_depth_srv_format).
 * @c rgb8_unorm has no DXGI format and is stored as @c R8G8B8A8_UNORM,
 * its texels widened with an opaque alpha on upload, as on Vulkan; ASTC
 * has none either and is reported unsupported.
 */

#pragma once

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/resource_state.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    /** @brief The format views of a texture of @p format read and write; @c UNKNOWN when there is none. */
    DXGI_FORMAT dxgi_format(texture_format format) noexcept;

    /** @brief The format a texture of @p format is created with: typeless for a depth format. */
    DXGI_FORMAT dxgi_resource_format(texture_format format) noexcept;

    /** @brief The shader-resource view format of a depth @p format's depth plane. */
    DXGI_FORMAT dxgi_depth_srv_format(texture_format format) noexcept;

    /** @brief The state a texture or buffer is in for the tracker's @p state. */
    D3D12_RESOURCE_STATES d3d12_state(resource_state state) noexcept;

    /** @brief The vertex-attribute format of @p attribute. */
    DXGI_FORMAT dxgi_vertex_format(const vertex_attribute& attribute) noexcept;

    D3D12_BLEND d3d12_blend(blend_factor factor) noexcept;
    D3D12_BLEND_OP d3d12_blend_op(blend_op op) noexcept;
    D3D12_COMPARISON_FUNC d3d12_compare(compare_function function) noexcept;
    D3D12_CULL_MODE d3d12_cull(cull_mode mode) noexcept;
    D3D12_STENCIL_OP d3d12_stencil_op(stencil_op op) noexcept;
    D3D12_TEXTURE_ADDRESS_MODE d3d12_address(address_mode mode) noexcept;
    D3D12_PRIMITIVE_TOPOLOGY_TYPE d3d12_topology_type(primitive_topology topology) noexcept;
    D3D12_PRIMITIVE_TOPOLOGY d3d12_topology(primitive_topology topology, uint32_t patch_control_points) noexcept;

    /** @brief The sampler of @p descriptor, already normalised (gpu/sampler_cache.hpp). */
    D3D12_SAMPLER_DESC d3d12_sampler_desc(const sampler_descriptor& descriptor) noexcept;
} // namespace rendering_engine::gpu::backend::d3d12
