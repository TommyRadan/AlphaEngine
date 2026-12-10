// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/metal/mtl_translate.hpp>

namespace rendering_engine::gpu::backend::metal
{
    MTL::PixelFormat to_mtl_pixel_format(texture_format format)
    {
        switch (format)
        {
        case texture_format::rgba8_unorm:
        case texture_format::rgb8_unorm:
            return MTL::PixelFormatRGBA8Unorm;
        case texture_format::rgba8_srgb:
            return MTL::PixelFormatRGBA8Unorm_sRGB;
        case texture_format::r8_unorm:
            return MTL::PixelFormatR8Unorm;
        case texture_format::rgba16_float:
            return MTL::PixelFormatRGBA16Float;
        case texture_format::rg16_float:
            return MTL::PixelFormatRG16Float;
        case texture_format::rgba32_float:
            return MTL::PixelFormatRGBA32Float;
        case texture_format::r32_float:
            return MTL::PixelFormatR32Float;
        case texture_format::rg8_unorm:
            return MTL::PixelFormatRG8Unorm;
        case texture_format::r16_float:
            return MTL::PixelFormatR16Float;
        case texture_format::r32_uint:
            return MTL::PixelFormatR32Uint;
        case texture_format::r8_uint:
            return MTL::PixelFormatR8Uint;
        case texture_format::rg32_float:
            return MTL::PixelFormatRG32Float;
        case texture_format::depth24:
        case texture_format::depth32_float:
            return MTL::PixelFormatDepth32Float;
        case texture_format::depth24_stencil8:
            return MTL::PixelFormatDepth32Float_Stencil8;
        case texture_format::bc1_rgba_unorm:
            return MTL::PixelFormatBC1_RGBA;
        case texture_format::bc1_rgba_srgb:
            return MTL::PixelFormatBC1_RGBA_sRGB;
        case texture_format::bc3_rgba_unorm:
            return MTL::PixelFormatBC3_RGBA;
        case texture_format::bc3_rgba_srgb:
            return MTL::PixelFormatBC3_RGBA_sRGB;
        case texture_format::bc4_r_unorm:
            return MTL::PixelFormatBC4_RUnorm;
        case texture_format::bc5_rg_unorm:
            return MTL::PixelFormatBC5_RGUnorm;
        case texture_format::bc7_rgba_unorm:
            return MTL::PixelFormatBC7_RGBAUnorm;
        case texture_format::bc7_rgba_srgb:
            return MTL::PixelFormatBC7_RGBAUnorm_sRGB;
        case texture_format::astc_4x4_unorm:
            return MTL::PixelFormatASTC_4x4_LDR;
        case texture_format::astc_4x4_srgb:
            return MTL::PixelFormatASTC_4x4_sRGB;
        }
        return MTL::PixelFormatInvalid;
    }

    bool has_mtl_stencil(MTL::PixelFormat format)
    {
        return format == MTL::PixelFormatDepth32Float_Stencil8 || format == MTL::PixelFormatDepth24Unorm_Stencil8 ||
               format == MTL::PixelFormatStencil8;
    }

    uint32_t stored_texel_bytes(texture_format format)
    {
        switch (format)
        {
        case texture_format::rgb8_unorm:
            return 4;
        case texture_format::depth24_stencil8:
            return 8;
        default:
            return texel_size_bytes(format);
        }
    }

    MTL::TextureType to_mtl_texture_type(texture_dimension dimension, uint32_t sample_count)
    {
        switch (dimension)
        {
        case texture_dimension::d2:
            return sample_count > 1 ? MTL::TextureType2DMultisample : MTL::TextureType2D;
        case texture_dimension::d3:
            return MTL::TextureType3D;
        case texture_dimension::cube:
            return MTL::TextureTypeCube;
        case texture_dimension::d2_array:
            return sample_count > 1 ? MTL::TextureType2DMultisampleArray : MTL::TextureType2DArray;
        }
        return MTL::TextureType2D;
    }

    MTL::VertexFormat to_mtl_vertex_format(const vertex_attribute& attribute)
    {
        const uint32_t n = attribute.components;
        const bool norm = attribute.normalized;
        switch (attribute.type)
        {
        case scalar_type::float32:
            switch (n)
            {
            case 1:
                return MTL::VertexFormatFloat;
            case 2:
                return MTL::VertexFormatFloat2;
            case 3:
                return MTL::VertexFormatFloat3;
            case 4:
                return MTL::VertexFormatFloat4;
            default:
                break;
            }
            break;
        case scalar_type::int32:
            switch (n)
            {
            case 1:
                return MTL::VertexFormatInt;
            case 2:
                return MTL::VertexFormatInt2;
            case 3:
                return MTL::VertexFormatInt3;
            case 4:
                return MTL::VertexFormatInt4;
            default:
                break;
            }
            break;
        case scalar_type::uint32:
            switch (n)
            {
            case 1:
                return MTL::VertexFormatUInt;
            case 2:
                return MTL::VertexFormatUInt2;
            case 3:
                return MTL::VertexFormatUInt3;
            case 4:
                return MTL::VertexFormatUInt4;
            default:
                break;
            }
            break;
        case scalar_type::int16:
            switch (n)
            {
            case 1:
                return norm ? MTL::VertexFormatShortNormalized : MTL::VertexFormatShort;
            case 2:
                return norm ? MTL::VertexFormatShort2Normalized : MTL::VertexFormatShort2;
            case 3:
                return norm ? MTL::VertexFormatShort3Normalized : MTL::VertexFormatShort3;
            case 4:
                return norm ? MTL::VertexFormatShort4Normalized : MTL::VertexFormatShort4;
            default:
                break;
            }
            break;
        case scalar_type::uint16:
            switch (n)
            {
            case 1:
                return norm ? MTL::VertexFormatUShortNormalized : MTL::VertexFormatUShort;
            case 2:
                return norm ? MTL::VertexFormatUShort2Normalized : MTL::VertexFormatUShort2;
            case 3:
                return norm ? MTL::VertexFormatUShort3Normalized : MTL::VertexFormatUShort3;
            case 4:
                return norm ? MTL::VertexFormatUShort4Normalized : MTL::VertexFormatUShort4;
            default:
                break;
            }
            break;
        case scalar_type::int8:
            switch (n)
            {
            case 1:
                return norm ? MTL::VertexFormatCharNormalized : MTL::VertexFormatChar;
            case 2:
                return norm ? MTL::VertexFormatChar2Normalized : MTL::VertexFormatChar2;
            case 3:
                return norm ? MTL::VertexFormatChar3Normalized : MTL::VertexFormatChar3;
            case 4:
                return norm ? MTL::VertexFormatChar4Normalized : MTL::VertexFormatChar4;
            default:
                break;
            }
            break;
        case scalar_type::uint8:
            switch (n)
            {
            case 1:
                return norm ? MTL::VertexFormatUCharNormalized : MTL::VertexFormatUChar;
            case 2:
                return norm ? MTL::VertexFormatUChar2Normalized : MTL::VertexFormatUChar2;
            case 3:
                return norm ? MTL::VertexFormatUChar3Normalized : MTL::VertexFormatUChar3;
            case 4:
                return norm ? MTL::VertexFormatUChar4Normalized : MTL::VertexFormatUChar4;
            default:
                break;
            }
            break;
        }
        return MTL::VertexFormatInvalid;
    }

    MTL::BlendFactor to_mtl_blend_factor(blend_factor factor)
    {
        switch (factor)
        {
        case blend_factor::zero:
            return MTL::BlendFactorZero;
        case blend_factor::one:
            return MTL::BlendFactorOne;
        case blend_factor::src_color:
            return MTL::BlendFactorSourceColor;
        case blend_factor::one_minus_src_color:
            return MTL::BlendFactorOneMinusSourceColor;
        case blend_factor::dst_color:
            return MTL::BlendFactorDestinationColor;
        case blend_factor::one_minus_dst_color:
            return MTL::BlendFactorOneMinusDestinationColor;
        case blend_factor::src_alpha:
            return MTL::BlendFactorSourceAlpha;
        case blend_factor::one_minus_src_alpha:
            return MTL::BlendFactorOneMinusSourceAlpha;
        case blend_factor::dst_alpha:
            return MTL::BlendFactorDestinationAlpha;
        case blend_factor::one_minus_dst_alpha:
            return MTL::BlendFactorOneMinusDestinationAlpha;
        }
        return MTL::BlendFactorOne;
    }

    MTL::BlendOperation to_mtl_blend_operation(blend_op op)
    {
        switch (op)
        {
        case blend_op::add:
            return MTL::BlendOperationAdd;
        case blend_op::subtract:
            return MTL::BlendOperationSubtract;
        case blend_op::reverse_subtract:
            return MTL::BlendOperationReverseSubtract;
        case blend_op::min:
            return MTL::BlendOperationMin;
        case blend_op::max:
            return MTL::BlendOperationMax;
        }
        return MTL::BlendOperationAdd;
    }

    MTL::ColorWriteMask to_mtl_color_write_mask(color_write_mask mask)
    {
        MTL::ColorWriteMask result = MTL::ColorWriteMaskNone;
        if ((mask & color_write_red) != 0u)
        {
            result |= MTL::ColorWriteMaskRed;
        }
        if ((mask & color_write_green) != 0u)
        {
            result |= MTL::ColorWriteMaskGreen;
        }
        if ((mask & color_write_blue) != 0u)
        {
            result |= MTL::ColorWriteMaskBlue;
        }
        if ((mask & color_write_alpha) != 0u)
        {
            result |= MTL::ColorWriteMaskAlpha;
        }
        return result;
    }

    MTL::CompareFunction to_mtl_compare_function(compare_function function)
    {
        switch (function)
        {
        case compare_function::never:
            return MTL::CompareFunctionNever;
        case compare_function::less:
            return MTL::CompareFunctionLess;
        case compare_function::equal:
            return MTL::CompareFunctionEqual;
        case compare_function::less_equal:
            return MTL::CompareFunctionLessEqual;
        case compare_function::greater:
            return MTL::CompareFunctionGreater;
        case compare_function::not_equal:
            return MTL::CompareFunctionNotEqual;
        case compare_function::greater_equal:
            return MTL::CompareFunctionGreaterEqual;
        case compare_function::always:
            return MTL::CompareFunctionAlways;
        }
        return MTL::CompareFunctionAlways;
    }

    MTL::StencilOperation to_mtl_stencil_operation(stencil_op op)
    {
        switch (op)
        {
        case stencil_op::keep:
            return MTL::StencilOperationKeep;
        case stencil_op::zero:
            return MTL::StencilOperationZero;
        case stencil_op::replace:
            return MTL::StencilOperationReplace;
        case stencil_op::increment_clamp:
            return MTL::StencilOperationIncrementClamp;
        case stencil_op::decrement_clamp:
            return MTL::StencilOperationDecrementClamp;
        case stencil_op::invert:
            return MTL::StencilOperationInvert;
        case stencil_op::increment_wrap:
            return MTL::StencilOperationIncrementWrap;
        case stencil_op::decrement_wrap:
            return MTL::StencilOperationDecrementWrap;
        }
        return MTL::StencilOperationKeep;
    }

    MTL::CullMode to_mtl_cull_mode(cull_mode mode)
    {
        switch (mode)
        {
        case cull_mode::none:
            return MTL::CullModeNone;
        case cull_mode::front:
            return MTL::CullModeFront;
        case cull_mode::back:
            return MTL::CullModeBack;
        }
        return MTL::CullModeNone;
    }

    MTL::Winding to_mtl_winding(front_face face)
    {
        // Metal decides the facing of a triangle as it appears in its y-up
        // NDC picture, the picture the engine's winding is named in.
        return face == front_face::counter_clockwise ? MTL::WindingCounterClockwise : MTL::WindingClockwise;
    }

    MTL::TriangleFillMode to_mtl_fill_mode(polygon_mode mode)
    {
        // Metal fills or outlines; a point fill outlines as the closest form.
        return mode == polygon_mode::fill ? MTL::TriangleFillModeFill : MTL::TriangleFillModeLines;
    }

    MTL::PrimitiveType to_mtl_primitive_type(primitive_topology topology)
    {
        switch (topology)
        {
        case primitive_topology::triangles:
        case primitive_topology::patches:
            return MTL::PrimitiveTypeTriangle;
        case primitive_topology::lines:
            return MTL::PrimitiveTypeLine;
        case primitive_topology::points:
            return MTL::PrimitiveTypePoint;
        }
        return MTL::PrimitiveTypeTriangle;
    }

    MTL::PrimitiveTopologyClass to_mtl_topology_class(primitive_topology topology)
    {
        switch (topology)
        {
        case primitive_topology::triangles:
        case primitive_topology::patches:
            return MTL::PrimitiveTopologyClassTriangle;
        case primitive_topology::lines:
            return MTL::PrimitiveTopologyClassLine;
        case primitive_topology::points:
            return MTL::PrimitiveTopologyClassPoint;
        }
        return MTL::PrimitiveTopologyClassTriangle;
    }

    MTL::SamplerAddressMode to_mtl_address_mode(address_mode mode)
    {
        switch (mode)
        {
        case address_mode::clamp_edge:
            return MTL::SamplerAddressModeClampToEdge;
        case address_mode::clamp_border:
            return MTL::SamplerAddressModeClampToBorderColor;
        case address_mode::repeat:
            return MTL::SamplerAddressModeRepeat;
        case address_mode::mirrored_repeat:
            return MTL::SamplerAddressModeMirrorRepeat;
        }
        return MTL::SamplerAddressModeRepeat;
    }

    MTL::SamplerMinMagFilter to_mtl_filter(filter_mode mode)
    {
        return mode == filter_mode::nearest ? MTL::SamplerMinMagFilterNearest : MTL::SamplerMinMagFilterLinear;
    }

    MTL::SamplerMipFilter to_mtl_mip_filter(mipmap_mode mode)
    {
        switch (mode)
        {
        case mipmap_mode::none:
            return MTL::SamplerMipFilterNotMipmapped;
        case mipmap_mode::nearest:
            return MTL::SamplerMipFilterNearest;
        case mipmap_mode::linear:
            return MTL::SamplerMipFilterLinear;
        }
        return MTL::SamplerMipFilterNotMipmapped;
    }

    MTL::SamplerBorderColor to_mtl_border_color(border_color color)
    {
        switch (color)
        {
        case border_color::transparent_black:
            return MTL::SamplerBorderColorTransparentBlack;
        case border_color::opaque_black:
            return MTL::SamplerBorderColorOpaqueBlack;
        case border_color::opaque_white:
            return MTL::SamplerBorderColorOpaqueWhite;
        }
        return MTL::SamplerBorderColorOpaqueBlack;
    }

    MTL::LoadAction to_mtl_load_action(load_op op)
    {
        switch (op)
        {
        case load_op::load:
            return MTL::LoadActionLoad;
        case load_op::clear:
            return MTL::LoadActionClear;
        case load_op::dont_care:
            return MTL::LoadActionDontCare;
        }
        return MTL::LoadActionDontCare;
    }

    MTL::StoreAction to_mtl_store_action(store_op op)
    {
        return op == store_op::store ? MTL::StoreActionStore : MTL::StoreActionDontCare;
    }

    MTL::IndexType to_mtl_index_type(index_format format)
    {
        return format == index_format::uint16 ? MTL::IndexTypeUInt16 : MTL::IndexTypeUInt32;
    }
} // namespace rendering_engine::gpu::backend::metal
