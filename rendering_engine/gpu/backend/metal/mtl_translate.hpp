// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_translate.hpp
 * @brief The RHI's formats, states and enums as Metal names them.
 */

#pragma once

#include <Metal/Metal.hpp>

#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::metal
{
    /**
     * @brief The Metal pixel format a texture of @p format is created in.
     *
     * Both 24-bit depth formats become their 32-bit float form, the one
     * every Mac GPU renders and samples (Apple GPUs have no 24-bit depth);
     * @c rgb8_unorm becomes RGBA8, its texels widened on upload.
     */
    MTL::PixelFormat to_mtl_pixel_format(texture_format format);

    /// @brief The swapchain drawable's pixel format.
    constexpr MTL::PixelFormat drawable_pixel_format = MTL::PixelFormatBGRA8Unorm;

    /// @brief The pixel format of the swapchain target's depth plane.
    constexpr MTL::PixelFormat swapchain_depth_pixel_format = MTL::PixelFormatDepth32Float;

    /// @brief Whether @p format has a stencil plane in Metal.
    bool has_mtl_stencil(MTL::PixelFormat format);

    /// @brief Bytes per texel (per block for a compressed format) of @p format as it is stored.
    uint32_t stored_texel_bytes(texture_format format);

    MTL::TextureType to_mtl_texture_type(texture_dimension dimension, uint32_t sample_count);
    MTL::VertexFormat to_mtl_vertex_format(const vertex_attribute& attribute);
    MTL::BlendFactor to_mtl_blend_factor(blend_factor factor);
    MTL::BlendOperation to_mtl_blend_operation(blend_op op);
    MTL::ColorWriteMask to_mtl_color_write_mask(color_write_mask mask);
    MTL::CompareFunction to_mtl_compare_function(compare_function function);
    MTL::StencilOperation to_mtl_stencil_operation(stencil_op op);
    MTL::CullMode to_mtl_cull_mode(cull_mode mode);
    MTL::Winding to_mtl_winding(front_face face);
    MTL::TriangleFillMode to_mtl_fill_mode(polygon_mode mode);
    MTL::PrimitiveType to_mtl_primitive_type(primitive_topology topology);
    MTL::PrimitiveTopologyClass to_mtl_topology_class(primitive_topology topology);
    MTL::SamplerAddressMode to_mtl_address_mode(address_mode mode);
    MTL::SamplerMinMagFilter to_mtl_filter(filter_mode mode);
    MTL::SamplerMipFilter to_mtl_mip_filter(mipmap_mode mode);
    MTL::SamplerBorderColor to_mtl_border_color(border_color color);
    MTL::LoadAction to_mtl_load_action(load_op op);
    MTL::StoreAction to_mtl_store_action(store_op op);
    MTL::IndexType to_mtl_index_type(index_format format);
} // namespace rendering_engine::gpu::backend::metal
