// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wgpu_translate.hpp
 * @brief The WebGPU backend's translation of the RHI's enums and descriptors into webgpu.h's.
 *
 * WebGPU lacks a few of the RHI's formats and states, and the translation says how each falls back:
 *   - @c rgb8_unorm has no three-byte format: it is @c RGBA8Unorm, and its uploads are widened
 *     (@ref widened_upload_format);
 *   - @c depth24 and @c depth24_stencil8 are @c Depth24Plus and @c Depth24PlusStencil8, whose texels cannot be
 *     copied to a buffer;
 *   - @c clamp_border samples as @c ClampToEdge;
 *   - a line or point polygon mode fills.
 */

#pragma once

#include <webgpu/webgpu_cpp.h>

#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::webgpu
{
    /** @brief The WebGPU format @p format is created with. */
    wgpu::TextureFormat to_wgpu_format(texture_format format);

    /** @brief The RHI format a WebGPU format stands for, where there is one (the swapchain's, say). */
    bool from_wgpu_format(wgpu::TextureFormat format, texture_format& out);

    /** @brief The format an upload in @p format is widened to before WebGPU takes it: @p format itself but for @c
     * rgb8_unorm. */
    texture_format widened_upload_format(texture_format format);

    /** @brief The WebGPU storage texture format WGSL names @p name (@c rgba8unorm, @c r32float, ...). */
    wgpu::TextureFormat storage_format_from_wgsl(const char* name);

    wgpu::TextureViewDimension to_wgpu_view_dimension(texture_dimension dimension);
    wgpu::TextureDimension to_wgpu_texture_dimension(texture_dimension dimension);
    wgpu::AddressMode to_wgpu_address(address_mode mode);
    wgpu::FilterMode to_wgpu_filter(filter_mode mode);
    wgpu::MipmapFilterMode to_wgpu_mipmap_filter(mipmap_mode mode);
    wgpu::CompareFunction to_wgpu_compare(compare_function compare);
    wgpu::BlendFactor to_wgpu_blend_factor(blend_factor factor);
    wgpu::BlendOperation to_wgpu_blend_op(blend_op op);
    wgpu::StencilOperation to_wgpu_stencil_op(stencil_op op);
    wgpu::CullMode to_wgpu_cull(cull_mode mode);
    wgpu::FrontFace to_wgpu_front_face(front_face face);
    wgpu::PrimitiveTopology to_wgpu_topology(primitive_topology topology);
    wgpu::IndexFormat to_wgpu_index_format(index_format format);
    wgpu::ShaderStage to_wgpu_stages(shader_stages stages);
    wgpu::StorageTextureAccess to_wgpu_storage_access(storage_access access);
    wgpu::LoadOp to_wgpu_load(load_op op);
    wgpu::StoreOp to_wgpu_store(store_op op);
    wgpu::ColorWriteMask to_wgpu_write_mask(color_write_mask mask);

    /** @brief The value of no vertex format, which webgpu.h's enum does not name. */
    inline constexpr wgpu::VertexFormat no_vertex_format = static_cast<wgpu::VertexFormat>(0);

    /** @brief The WebGPU vertex format of @p components of @p type, @p normalized or not; @ref no_vertex_format where
     * there is none. */
    wgpu::VertexFormat to_wgpu_vertex_format(scalar_type type, uint32_t components, bool normalized);

    /** @brief The buffer usages a buffer of @p usage is created with (copies in and out always). */
    wgpu::BufferUsage to_wgpu_buffer_usage(buffer_usage usage);

    /** @brief The texture usages a texture of @p usage in @p format is created with. */
    wgpu::TextureUsage to_wgpu_texture_usage(texture_usage usage);
} // namespace rendering_engine::gpu::backend::webgpu
