// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/webgpu/wgpu_translate.hpp>

#include <cstring>

namespace rendering_engine::gpu::backend::webgpu
{
    wgpu::TextureFormat to_wgpu_format(texture_format format)
    {
        switch (format)
        {
        case texture_format::rgba8_unorm:
        case texture_format::rgb8_unorm:
            return wgpu::TextureFormat::RGBA8Unorm;
        case texture_format::rgba8_srgb:
            return wgpu::TextureFormat::RGBA8UnormSrgb;
        case texture_format::r8_unorm:
            return wgpu::TextureFormat::R8Unorm;
        case texture_format::rgba16_float:
            return wgpu::TextureFormat::RGBA16Float;
        case texture_format::rg16_float:
            return wgpu::TextureFormat::RG16Float;
        case texture_format::rgba32_float:
            return wgpu::TextureFormat::RGBA32Float;
        case texture_format::r32_float:
            return wgpu::TextureFormat::R32Float;
        case texture_format::rg8_unorm:
            return wgpu::TextureFormat::RG8Unorm;
        case texture_format::r16_float:
            return wgpu::TextureFormat::R16Float;
        case texture_format::r32_uint:
            return wgpu::TextureFormat::R32Uint;
        case texture_format::r8_uint:
            return wgpu::TextureFormat::R8Uint;
        case texture_format::rg32_float:
            return wgpu::TextureFormat::RG32Float;
        case texture_format::depth24:
            return wgpu::TextureFormat::Depth24Plus;
        case texture_format::depth32_float:
            return wgpu::TextureFormat::Depth32Float;
        case texture_format::depth24_stencil8:
            return wgpu::TextureFormat::Depth24PlusStencil8;
        case texture_format::bc1_rgba_unorm:
            return wgpu::TextureFormat::BC1RGBAUnorm;
        case texture_format::bc1_rgba_srgb:
            return wgpu::TextureFormat::BC1RGBAUnormSrgb;
        case texture_format::bc3_rgba_unorm:
            return wgpu::TextureFormat::BC3RGBAUnorm;
        case texture_format::bc3_rgba_srgb:
            return wgpu::TextureFormat::BC3RGBAUnormSrgb;
        case texture_format::bc4_r_unorm:
            return wgpu::TextureFormat::BC4RUnorm;
        case texture_format::bc5_rg_unorm:
            return wgpu::TextureFormat::BC5RGUnorm;
        case texture_format::bc7_rgba_unorm:
            return wgpu::TextureFormat::BC7RGBAUnorm;
        case texture_format::bc7_rgba_srgb:
            return wgpu::TextureFormat::BC7RGBAUnormSrgb;
        case texture_format::astc_4x4_unorm:
            return wgpu::TextureFormat::ASTC4x4Unorm;
        case texture_format::astc_4x4_srgb:
            return wgpu::TextureFormat::ASTC4x4UnormSrgb;
        }
        return wgpu::TextureFormat::RGBA8Unorm;
    }

    bool from_wgpu_format(wgpu::TextureFormat format, texture_format& out)
    {
        switch (format)
        {
        case wgpu::TextureFormat::RGBA8Unorm:
            out = texture_format::rgba8_unorm;
            return true;
        case wgpu::TextureFormat::RGBA8UnormSrgb:
            out = texture_format::rgba8_srgb;
            return true;
        case wgpu::TextureFormat::RGBA16Float:
            out = texture_format::rgba16_float;
            return true;
        default:
            return false;
        }
    }

    texture_format widened_upload_format(texture_format format)
    {
        return format == texture_format::rgb8_unorm ? texture_format::rgba8_unorm : format;
    }

    wgpu::TextureFormat storage_format_from_wgsl(const char* name)
    {
        struct entry
        {
            const char* name;
            wgpu::TextureFormat format;
        };
        static constexpr entry formats[] = {
            {"rgba8unorm", wgpu::TextureFormat::RGBA8Unorm},   {"rgba8snorm", wgpu::TextureFormat::RGBA8Snorm},
            {"rgba8uint", wgpu::TextureFormat::RGBA8Uint},     {"rgba8sint", wgpu::TextureFormat::RGBA8Sint},
            {"rgba16uint", wgpu::TextureFormat::RGBA16Uint},   {"rgba16sint", wgpu::TextureFormat::RGBA16Sint},
            {"rgba16float", wgpu::TextureFormat::RGBA16Float}, {"r32uint", wgpu::TextureFormat::R32Uint},
            {"r32sint", wgpu::TextureFormat::R32Sint},         {"r32float", wgpu::TextureFormat::R32Float},
            {"rg32uint", wgpu::TextureFormat::RG32Uint},       {"rg32sint", wgpu::TextureFormat::RG32Sint},
            {"rg32float", wgpu::TextureFormat::RG32Float},     {"rgba32uint", wgpu::TextureFormat::RGBA32Uint},
            {"rgba32sint", wgpu::TextureFormat::RGBA32Sint},   {"rgba32float", wgpu::TextureFormat::RGBA32Float},
            {"bgra8unorm", wgpu::TextureFormat::BGRA8Unorm},   {"r8unorm", wgpu::TextureFormat::R8Unorm},
            {"rg8unorm", wgpu::TextureFormat::RG8Unorm},       {"r16float", wgpu::TextureFormat::R16Float},
            {"rg16float", wgpu::TextureFormat::RG16Float},
        };
        for (const entry& candidate : formats)
        {
            if (std::strcmp(candidate.name, name) == 0)
            {
                return candidate.format;
            }
        }
        return wgpu::TextureFormat::Undefined;
    }

    wgpu::TextureViewDimension to_wgpu_view_dimension(texture_dimension dimension)
    {
        switch (dimension)
        {
        case texture_dimension::d2:
            return wgpu::TextureViewDimension::e2D;
        case texture_dimension::d3:
            return wgpu::TextureViewDimension::e3D;
        case texture_dimension::cube:
            return wgpu::TextureViewDimension::Cube;
        case texture_dimension::d2_array:
            return wgpu::TextureViewDimension::e2DArray;
        }
        return wgpu::TextureViewDimension::e2D;
    }

    wgpu::TextureDimension to_wgpu_texture_dimension(texture_dimension dimension)
    {
        return dimension == texture_dimension::d3 ? wgpu::TextureDimension::e3D : wgpu::TextureDimension::e2D;
    }

    wgpu::AddressMode to_wgpu_address(address_mode mode)
    {
        switch (mode)
        {
        case address_mode::clamp_edge:
        case address_mode::clamp_border:
            return wgpu::AddressMode::ClampToEdge;
        case address_mode::repeat:
            return wgpu::AddressMode::Repeat;
        case address_mode::mirrored_repeat:
            return wgpu::AddressMode::MirrorRepeat;
        }
        return wgpu::AddressMode::Repeat;
    }

    wgpu::FilterMode to_wgpu_filter(filter_mode mode)
    {
        return mode == filter_mode::linear ? wgpu::FilterMode::Linear : wgpu::FilterMode::Nearest;
    }

    wgpu::MipmapFilterMode to_wgpu_mipmap_filter(mipmap_mode mode)
    {
        return mode == mipmap_mode::linear ? wgpu::MipmapFilterMode::Linear : wgpu::MipmapFilterMode::Nearest;
    }

    wgpu::CompareFunction to_wgpu_compare(compare_function compare)
    {
        switch (compare)
        {
        case compare_function::never:
            return wgpu::CompareFunction::Never;
        case compare_function::less:
            return wgpu::CompareFunction::Less;
        case compare_function::equal:
            return wgpu::CompareFunction::Equal;
        case compare_function::less_equal:
            return wgpu::CompareFunction::LessEqual;
        case compare_function::greater:
            return wgpu::CompareFunction::Greater;
        case compare_function::not_equal:
            return wgpu::CompareFunction::NotEqual;
        case compare_function::greater_equal:
            return wgpu::CompareFunction::GreaterEqual;
        case compare_function::always:
            return wgpu::CompareFunction::Always;
        }
        return wgpu::CompareFunction::Always;
    }

    wgpu::BlendFactor to_wgpu_blend_factor(blend_factor factor)
    {
        switch (factor)
        {
        case blend_factor::zero:
            return wgpu::BlendFactor::Zero;
        case blend_factor::one:
            return wgpu::BlendFactor::One;
        case blend_factor::src_color:
            return wgpu::BlendFactor::Src;
        case blend_factor::one_minus_src_color:
            return wgpu::BlendFactor::OneMinusSrc;
        case blend_factor::dst_color:
            return wgpu::BlendFactor::Dst;
        case blend_factor::one_minus_dst_color:
            return wgpu::BlendFactor::OneMinusDst;
        case blend_factor::src_alpha:
            return wgpu::BlendFactor::SrcAlpha;
        case blend_factor::one_minus_src_alpha:
            return wgpu::BlendFactor::OneMinusSrcAlpha;
        case blend_factor::dst_alpha:
            return wgpu::BlendFactor::DstAlpha;
        case blend_factor::one_minus_dst_alpha:
            return wgpu::BlendFactor::OneMinusDstAlpha;
        }
        return wgpu::BlendFactor::One;
    }

    wgpu::BlendOperation to_wgpu_blend_op(blend_op op)
    {
        switch (op)
        {
        case blend_op::add:
            return wgpu::BlendOperation::Add;
        case blend_op::subtract:
            return wgpu::BlendOperation::Subtract;
        case blend_op::reverse_subtract:
            return wgpu::BlendOperation::ReverseSubtract;
        case blend_op::min:
            return wgpu::BlendOperation::Min;
        case blend_op::max:
            return wgpu::BlendOperation::Max;
        }
        return wgpu::BlendOperation::Add;
    }

    wgpu::StencilOperation to_wgpu_stencil_op(stencil_op op)
    {
        switch (op)
        {
        case stencil_op::keep:
            return wgpu::StencilOperation::Keep;
        case stencil_op::zero:
            return wgpu::StencilOperation::Zero;
        case stencil_op::replace:
            return wgpu::StencilOperation::Replace;
        case stencil_op::increment_clamp:
            return wgpu::StencilOperation::IncrementClamp;
        case stencil_op::decrement_clamp:
            return wgpu::StencilOperation::DecrementClamp;
        case stencil_op::invert:
            return wgpu::StencilOperation::Invert;
        case stencil_op::increment_wrap:
            return wgpu::StencilOperation::IncrementWrap;
        case stencil_op::decrement_wrap:
            return wgpu::StencilOperation::DecrementWrap;
        }
        return wgpu::StencilOperation::Keep;
    }

    wgpu::CullMode to_wgpu_cull(cull_mode mode)
    {
        switch (mode)
        {
        case cull_mode::none:
            return wgpu::CullMode::None;
        case cull_mode::front:
            return wgpu::CullMode::Front;
        case cull_mode::back:
            return wgpu::CullMode::Back;
        }
        return wgpu::CullMode::None;
    }

    wgpu::FrontFace to_wgpu_front_face(front_face face)
    {
        // WebGPU's clip space is y-up as the RHI's is (coordinate_convention.hpp),
        // so the winding keeps its meaning.
        return face == front_face::clockwise ? wgpu::FrontFace::CW : wgpu::FrontFace::CCW;
    }

    wgpu::PrimitiveTopology to_wgpu_topology(primitive_topology topology)
    {
        switch (topology)
        {
        case primitive_topology::triangles:
        case primitive_topology::patches:
            return wgpu::PrimitiveTopology::TriangleList;
        case primitive_topology::lines:
            return wgpu::PrimitiveTopology::LineList;
        case primitive_topology::points:
            return wgpu::PrimitiveTopology::PointList;
        }
        return wgpu::PrimitiveTopology::TriangleList;
    }

    wgpu::IndexFormat to_wgpu_index_format(index_format format)
    {
        return format == index_format::uint16 ? wgpu::IndexFormat::Uint16 : wgpu::IndexFormat::Uint32;
    }

    wgpu::ShaderStage to_wgpu_stages(shader_stages stages)
    {
        wgpu::ShaderStage out = wgpu::ShaderStage::None;
        if ((stages & shader_stages_vertex) != 0u)
        {
            out |= wgpu::ShaderStage::Vertex;
        }
        if ((stages & shader_stages_fragment) != 0u)
        {
            out |= wgpu::ShaderStage::Fragment;
        }
        if ((stages & shader_stages_compute) != 0u)
        {
            out |= wgpu::ShaderStage::Compute;
        }
        return out;
    }

    wgpu::StorageTextureAccess to_wgpu_storage_access(storage_access access)
    {
        switch (access)
        {
        case storage_access::read_only:
            return wgpu::StorageTextureAccess::ReadOnly;
        case storage_access::write_only:
            return wgpu::StorageTextureAccess::WriteOnly;
        case storage_access::read_write:
            return wgpu::StorageTextureAccess::ReadWrite;
        }
        return wgpu::StorageTextureAccess::ReadWrite;
    }

    wgpu::LoadOp to_wgpu_load(load_op op)
    {
        // WebGPU has no "don't care" load: the attachment is cleared, which
        // costs no more on a tiler and leaves no stale contents.
        return op == load_op::load ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear;
    }

    wgpu::StoreOp to_wgpu_store(store_op op)
    {
        return op == store_op::store ? wgpu::StoreOp::Store : wgpu::StoreOp::Discard;
    }

    wgpu::ColorWriteMask to_wgpu_write_mask(color_write_mask mask)
    {
        wgpu::ColorWriteMask out = wgpu::ColorWriteMask::None;
        if ((mask & color_write_red) != 0u)
        {
            out |= wgpu::ColorWriteMask::Red;
        }
        if ((mask & color_write_green) != 0u)
        {
            out |= wgpu::ColorWriteMask::Green;
        }
        if ((mask & color_write_blue) != 0u)
        {
            out |= wgpu::ColorWriteMask::Blue;
        }
        if ((mask & color_write_alpha) != 0u)
        {
            out |= wgpu::ColorWriteMask::Alpha;
        }
        return out;
    }

    wgpu::VertexFormat to_wgpu_vertex_format(scalar_type type, uint32_t components, bool normalized)
    {
        using vf = wgpu::VertexFormat;
        if (components < 1 || components > 4)
        {
            return no_vertex_format;
        }
        const uint32_t index = components - 1;
        // Per component count 1..4; a three-component 8- or 16-bit format
        // does not exist in WebGPU.
        switch (type)
        {
        case scalar_type::float32:
        {
            constexpr vf formats[] = {vf::Float32, vf::Float32x2, vf::Float32x3, vf::Float32x4};
            return formats[index];
        }
        case scalar_type::int32:
        {
            constexpr vf formats[] = {vf::Sint32, vf::Sint32x2, vf::Sint32x3, vf::Sint32x4};
            return formats[index];
        }
        case scalar_type::uint32:
        {
            constexpr vf formats[] = {vf::Uint32, vf::Uint32x2, vf::Uint32x3, vf::Uint32x4};
            return formats[index];
        }
        case scalar_type::int16:
        {
            constexpr vf plain[] = {vf::Sint16, vf::Sint16x2, no_vertex_format, vf::Sint16x4};
            constexpr vf norm[] = {vf::Snorm16, vf::Snorm16x2, no_vertex_format, vf::Snorm16x4};
            return normalized ? norm[index] : plain[index];
        }
        case scalar_type::uint16:
        {
            constexpr vf plain[] = {vf::Uint16, vf::Uint16x2, no_vertex_format, vf::Uint16x4};
            constexpr vf norm[] = {vf::Unorm16, vf::Unorm16x2, no_vertex_format, vf::Unorm16x4};
            return normalized ? norm[index] : plain[index];
        }
        case scalar_type::int8:
        {
            constexpr vf plain[] = {vf::Sint8, vf::Sint8x2, no_vertex_format, vf::Sint8x4};
            constexpr vf norm[] = {vf::Snorm8, vf::Snorm8x2, no_vertex_format, vf::Snorm8x4};
            return normalized ? norm[index] : plain[index];
        }
        case scalar_type::uint8:
        {
            constexpr vf plain[] = {vf::Uint8, vf::Uint8x2, no_vertex_format, vf::Uint8x4};
            constexpr vf norm[] = {vf::Unorm8, vf::Unorm8x2, no_vertex_format, vf::Unorm8x4};
            return normalized ? norm[index] : plain[index];
        }
        }
        return no_vertex_format;
    }

    wgpu::BufferUsage to_wgpu_buffer_usage(buffer_usage usage)
    {
        wgpu::BufferUsage out = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::CopySrc;
        if ((usage & buffer_usage_vertex) != 0u)
        {
            out |= wgpu::BufferUsage::Vertex;
        }
        if ((usage & buffer_usage_index) != 0u)
        {
            out |= wgpu::BufferUsage::Index;
        }
        if ((usage & buffer_usage_uniform) != 0u)
        {
            out |= wgpu::BufferUsage::Uniform;
        }
        if ((usage & buffer_usage_storage) != 0u)
        {
            out |= wgpu::BufferUsage::Storage;
        }
        if ((usage & buffer_usage_indirect) != 0u)
        {
            out |= wgpu::BufferUsage::Indirect;
        }
        return out;
    }

    wgpu::TextureUsage to_wgpu_texture_usage(texture_usage usage)
    {
        // Every texture can be copied in and out and sampled: the engine
        // reads back and samples what it renders.
        wgpu::TextureUsage out =
            wgpu::TextureUsage::CopyDst | wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::TextureBinding;
        if ((usage & texture_usage_render_attachment) != 0u)
        {
            out |= wgpu::TextureUsage::RenderAttachment;
        }
        if ((usage & (texture_usage_storage | texture_usage_storage_read | texture_usage_storage_atomic)) != 0u)
        {
            out |= wgpu::TextureUsage::StorageBinding;
        }
        return out;
    }
} // namespace rendering_engine::gpu::backend::webgpu
