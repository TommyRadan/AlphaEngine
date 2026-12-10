// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/d3d12/d3d12_translate.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    DXGI_FORMAT dxgi_format(texture_format format) noexcept
    {
        switch (format)
        {
        case texture_format::rgba8_unorm:
        case texture_format::rgb8_unorm:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case texture_format::rgba8_srgb:
            return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case texture_format::r8_unorm:
            return DXGI_FORMAT_R8_UNORM;
        case texture_format::rgba16_float:
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case texture_format::rg16_float:
            return DXGI_FORMAT_R16G16_FLOAT;
        case texture_format::rgba32_float:
            return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case texture_format::r32_float:
            return DXGI_FORMAT_R32_FLOAT;
        case texture_format::rg8_unorm:
            return DXGI_FORMAT_R8G8_UNORM;
        case texture_format::r16_float:
            return DXGI_FORMAT_R16_FLOAT;
        case texture_format::r32_uint:
            return DXGI_FORMAT_R32_UINT;
        case texture_format::r8_uint:
            return DXGI_FORMAT_R8_UINT;
        case texture_format::rg32_float:
            return DXGI_FORMAT_R32G32_FLOAT;
        case texture_format::depth24:
        case texture_format::depth32_float:
            return DXGI_FORMAT_D32_FLOAT;
        case texture_format::depth24_stencil8:
            return DXGI_FORMAT_D24_UNORM_S8_UINT;
        case texture_format::bc1_rgba_unorm:
            return DXGI_FORMAT_BC1_UNORM;
        case texture_format::bc1_rgba_srgb:
            return DXGI_FORMAT_BC1_UNORM_SRGB;
        case texture_format::bc3_rgba_unorm:
            return DXGI_FORMAT_BC3_UNORM;
        case texture_format::bc3_rgba_srgb:
            return DXGI_FORMAT_BC3_UNORM_SRGB;
        case texture_format::bc4_r_unorm:
            return DXGI_FORMAT_BC4_UNORM;
        case texture_format::bc5_rg_unorm:
            return DXGI_FORMAT_BC5_UNORM;
        case texture_format::bc7_rgba_unorm:
            return DXGI_FORMAT_BC7_UNORM;
        case texture_format::bc7_rgba_srgb:
            return DXGI_FORMAT_BC7_UNORM_SRGB;
        case texture_format::astc_4x4_unorm:
        case texture_format::astc_4x4_srgb:
            return DXGI_FORMAT_UNKNOWN;
        }
        return DXGI_FORMAT_UNKNOWN;
    }

    DXGI_FORMAT dxgi_resource_format(texture_format format) noexcept
    {
        switch (format)
        {
        case texture_format::depth24:
        case texture_format::depth32_float:
            return DXGI_FORMAT_R32_TYPELESS;
        case texture_format::depth24_stencil8:
            return DXGI_FORMAT_R24G8_TYPELESS;
        default:
            break;
        }
        return dxgi_format(format);
    }

    DXGI_FORMAT dxgi_depth_srv_format(texture_format format) noexcept
    {
        switch (format)
        {
        case texture_format::depth24:
        case texture_format::depth32_float:
            return DXGI_FORMAT_R32_FLOAT;
        case texture_format::depth24_stencil8:
            return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        default:
            break;
        }
        return dxgi_format(format);
    }

    D3D12_RESOURCE_STATES d3d12_state(resource_state state) noexcept
    {
        D3D12_RESOURCE_STATES out = D3D12_RESOURCE_STATE_COMMON;
        const auto has = [state](resource_state bit) { return state_contains(state, bit); };
        if (has(resource_state::render_target))
        {
            out |= D3D12_RESOURCE_STATE_RENDER_TARGET;
        }
        if (has(resource_state::depth_write))
        {
            out |= D3D12_RESOURCE_STATE_DEPTH_WRITE;
        }
        if (has(resource_state::depth_read))
        {
            out |= D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }
        if (has(resource_state::shader_read))
        {
            out |= D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }
        if (has(resource_state::storage))
        {
            out |= D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
        if (has(resource_state::copy_src) || has(resource_state::host_read))
        {
            out |= D3D12_RESOURCE_STATE_COPY_SOURCE;
        }
        if (has(resource_state::copy_dst))
        {
            out |= D3D12_RESOURCE_STATE_COPY_DEST;
        }
        if (has(resource_state::vertex_buffer) || has(resource_state::uniform_buffer))
        {
            out |= D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        }
        if (has(resource_state::index_buffer))
        {
            out |= D3D12_RESOURCE_STATE_INDEX_BUFFER;
        }
        if (has(resource_state::indirect_buffer))
        {
            out |= D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
        }
        if (has(resource_state::shading_rate))
        {
            out |= D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE;
        }
        // present is COMMON.
        return out;
    }

    DXGI_FORMAT dxgi_vertex_format(const vertex_attribute& attribute) noexcept
    {
        const uint32_t n = attribute.components;
        const bool norm = attribute.normalized;
        switch (attribute.type)
        {
        case scalar_type::float32:
            switch (n)
            {
            case 1:
                return DXGI_FORMAT_R32_FLOAT;
            case 2:
                return DXGI_FORMAT_R32G32_FLOAT;
            case 3:
                return DXGI_FORMAT_R32G32B32_FLOAT;
            default:
                return DXGI_FORMAT_R32G32B32A32_FLOAT;
            }
        case scalar_type::int32:
            switch (n)
            {
            case 1:
                return DXGI_FORMAT_R32_SINT;
            case 2:
                return DXGI_FORMAT_R32G32_SINT;
            case 3:
                return DXGI_FORMAT_R32G32B32_SINT;
            default:
                return DXGI_FORMAT_R32G32B32A32_SINT;
            }
        case scalar_type::uint32:
            switch (n)
            {
            case 1:
                return DXGI_FORMAT_R32_UINT;
            case 2:
                return DXGI_FORMAT_R32G32_UINT;
            case 3:
                return DXGI_FORMAT_R32G32B32_UINT;
            default:
                return DXGI_FORMAT_R32G32B32A32_UINT;
            }
        case scalar_type::int16:
            switch (n)
            {
            case 1:
                return norm ? DXGI_FORMAT_R16_SNORM : DXGI_FORMAT_R16_SINT;
            case 2:
                return norm ? DXGI_FORMAT_R16G16_SNORM : DXGI_FORMAT_R16G16_SINT;
            default:
                return norm ? DXGI_FORMAT_R16G16B16A16_SNORM : DXGI_FORMAT_R16G16B16A16_SINT;
            }
        case scalar_type::uint16:
            switch (n)
            {
            case 1:
                return norm ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R16_UINT;
            case 2:
                return norm ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R16G16_UINT;
            default:
                return norm ? DXGI_FORMAT_R16G16B16A16_UNORM : DXGI_FORMAT_R16G16B16A16_UINT;
            }
        case scalar_type::int8:
            switch (n)
            {
            case 1:
                return norm ? DXGI_FORMAT_R8_SNORM : DXGI_FORMAT_R8_SINT;
            case 2:
                return norm ? DXGI_FORMAT_R8G8_SNORM : DXGI_FORMAT_R8G8_SINT;
            default:
                return norm ? DXGI_FORMAT_R8G8B8A8_SNORM : DXGI_FORMAT_R8G8B8A8_SINT;
            }
        case scalar_type::uint8:
            switch (n)
            {
            case 1:
                return norm ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8_UINT;
            case 2:
                return norm ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R8G8_UINT;
            default:
                return norm ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UINT;
            }
        }
        return DXGI_FORMAT_R32G32B32A32_FLOAT;
    }

    D3D12_BLEND d3d12_blend(blend_factor factor) noexcept
    {
        switch (factor)
        {
        case blend_factor::zero:
            return D3D12_BLEND_ZERO;
        case blend_factor::one:
            return D3D12_BLEND_ONE;
        case blend_factor::src_color:
            return D3D12_BLEND_SRC_COLOR;
        case blend_factor::one_minus_src_color:
            return D3D12_BLEND_INV_SRC_COLOR;
        case blend_factor::dst_color:
            return D3D12_BLEND_DEST_COLOR;
        case blend_factor::one_minus_dst_color:
            return D3D12_BLEND_INV_DEST_COLOR;
        case blend_factor::src_alpha:
            return D3D12_BLEND_SRC_ALPHA;
        case blend_factor::one_minus_src_alpha:
            return D3D12_BLEND_INV_SRC_ALPHA;
        case blend_factor::dst_alpha:
            return D3D12_BLEND_DEST_ALPHA;
        case blend_factor::one_minus_dst_alpha:
            return D3D12_BLEND_INV_DEST_ALPHA;
        }
        return D3D12_BLEND_ONE;
    }

    D3D12_BLEND_OP d3d12_blend_op(blend_op op) noexcept
    {
        switch (op)
        {
        case blend_op::add:
            return D3D12_BLEND_OP_ADD;
        case blend_op::subtract:
            return D3D12_BLEND_OP_SUBTRACT;
        case blend_op::reverse_subtract:
            return D3D12_BLEND_OP_REV_SUBTRACT;
        case blend_op::min:
            return D3D12_BLEND_OP_MIN;
        case blend_op::max:
            return D3D12_BLEND_OP_MAX;
        }
        return D3D12_BLEND_OP_ADD;
    }

    D3D12_COMPARISON_FUNC d3d12_compare(compare_function function) noexcept
    {
        switch (function)
        {
        case compare_function::never:
            return D3D12_COMPARISON_FUNC_NEVER;
        case compare_function::less:
            return D3D12_COMPARISON_FUNC_LESS;
        case compare_function::equal:
            return D3D12_COMPARISON_FUNC_EQUAL;
        case compare_function::less_equal:
            return D3D12_COMPARISON_FUNC_LESS_EQUAL;
        case compare_function::greater:
            return D3D12_COMPARISON_FUNC_GREATER;
        case compare_function::not_equal:
            return D3D12_COMPARISON_FUNC_NOT_EQUAL;
        case compare_function::greater_equal:
            return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        case compare_function::always:
            return D3D12_COMPARISON_FUNC_ALWAYS;
        }
        return D3D12_COMPARISON_FUNC_ALWAYS;
    }

    D3D12_CULL_MODE d3d12_cull(cull_mode mode) noexcept
    {
        switch (mode)
        {
        case cull_mode::none:
            return D3D12_CULL_MODE_NONE;
        case cull_mode::front:
            return D3D12_CULL_MODE_FRONT;
        case cull_mode::back:
            return D3D12_CULL_MODE_BACK;
        }
        return D3D12_CULL_MODE_NONE;
    }

    D3D12_STENCIL_OP d3d12_stencil_op(stencil_op op) noexcept
    {
        switch (op)
        {
        case stencil_op::keep:
            return D3D12_STENCIL_OP_KEEP;
        case stencil_op::zero:
            return D3D12_STENCIL_OP_ZERO;
        case stencil_op::replace:
            return D3D12_STENCIL_OP_REPLACE;
        case stencil_op::increment_clamp:
            return D3D12_STENCIL_OP_INCR_SAT;
        case stencil_op::decrement_clamp:
            return D3D12_STENCIL_OP_DECR_SAT;
        case stencil_op::invert:
            return D3D12_STENCIL_OP_INVERT;
        case stencil_op::increment_wrap:
            return D3D12_STENCIL_OP_INCR;
        case stencil_op::decrement_wrap:
            return D3D12_STENCIL_OP_DECR;
        }
        return D3D12_STENCIL_OP_KEEP;
    }

    D3D12_TEXTURE_ADDRESS_MODE d3d12_address(address_mode mode) noexcept
    {
        switch (mode)
        {
        case address_mode::clamp_edge:
            return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        case address_mode::clamp_border:
            return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        case address_mode::repeat:
            return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        case address_mode::mirrored_repeat:
            return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
        }
        return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    }

    D3D12_PRIMITIVE_TOPOLOGY_TYPE d3d12_topology_type(primitive_topology topology) noexcept
    {
        switch (topology)
        {
        case primitive_topology::triangles:
            return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        case primitive_topology::lines:
            return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        case primitive_topology::points:
            return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
        case primitive_topology::patches:
            return D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
        }
        return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    }

    D3D12_PRIMITIVE_TOPOLOGY d3d12_topology(primitive_topology topology, uint32_t patch_control_points) noexcept
    {
        switch (topology)
        {
        case primitive_topology::triangles:
            return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        case primitive_topology::lines:
            return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
        case primitive_topology::points:
            return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
        case primitive_topology::patches:
        {
            const uint32_t points =
                patch_control_points < 1 ? 1 : (patch_control_points > 32 ? 32 : patch_control_points);
            return static_cast<D3D12_PRIMITIVE_TOPOLOGY>(D3D_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + points - 1);
        }
        }
        return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }

    D3D12_SAMPLER_DESC d3d12_sampler_desc(const sampler_descriptor& descriptor) noexcept
    {
        D3D12_SAMPLER_DESC out{};
        const bool anisotropic = descriptor.max_anisotropy > 1.0f;
        const bool min_linear = descriptor.min_filter == filter_mode::linear;
        const bool mag_linear = descriptor.mag_filter == filter_mode::linear;
        const bool mip_linear = descriptor.mipmap == mipmap_mode::linear;
        int filter = 0;
        if (anisotropic)
        {
            filter = D3D12_FILTER_ANISOTROPIC;
        }
        else
        {
            filter = (min_linear ? 0x10 : 0) | (mag_linear ? 0x4 : 0) | (mip_linear ? 0x1 : 0);
        }
        if (descriptor.compare_enabled)
        {
            filter |= 0x80;
        }
        out.Filter = static_cast<D3D12_FILTER>(filter);
        out.AddressU = d3d12_address(descriptor.address_u);
        out.AddressV = d3d12_address(descriptor.address_v);
        out.AddressW = d3d12_address(descriptor.address_w);
        out.MipLODBias = descriptor.lod_bias;
        out.MaxAnisotropy = anisotropic ? static_cast<UINT>(descriptor.max_anisotropy) : 1u;
        out.ComparisonFunc =
            descriptor.compare_enabled ? d3d12_compare(descriptor.compare) : D3D12_COMPARISON_FUNC_NEVER;
        switch (descriptor.border)
        {
        case border_color::transparent_black:
            break;
        case border_color::opaque_black:
            out.BorderColor[3] = 1.0f;
            break;
        case border_color::opaque_white:
            out.BorderColor[0] = 1.0f;
            out.BorderColor[1] = 1.0f;
            out.BorderColor[2] = 1.0f;
            out.BorderColor[3] = 1.0f;
            break;
        }
        out.MinLOD = descriptor.lod_min_clamp;
        out.MaxLOD = descriptor.lod_max_clamp >= lod_clamp_none ? D3D12_FLOAT32_MAX : descriptor.lod_max_clamp;
        return out;
    }
} // namespace rendering_engine::gpu::backend::d3d12
