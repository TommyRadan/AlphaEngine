// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/sampler_cache.hpp>

#include <functional>

namespace rendering_engine::gpu
{
    namespace
    {
        void hash_combine(size_t& seed, size_t value)
        {
            seed ^= value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
        }

        // +0 and -0 compare equal, so they must hash equal too.
        size_t hash_float(float value)
        {
            return std::hash<float>{}(value == 0.0f ? 0.0f : value);
        }

        template<typename Enum>
        size_t hash_enum(Enum value)
        {
            return std::hash<int>{}(static_cast<int>(value));
        }
    } // namespace

    sampler_descriptor
    normalize_sampler(const sampler_descriptor& descriptor, bool anisotropy_granted, float device_max_anisotropy)
    {
        sampler_descriptor result = descriptor;
        result.max_anisotropy =
            effective_anisotropy(descriptor.max_anisotropy, anisotropy_granted, device_max_anisotropy);
        if (result.mipmap == mipmap_mode::none)
        {
            result.lod_min_clamp = 0.0f;
            result.lod_max_clamp = 0.0f;
        }
        if (!result.compare_enabled)
        {
            result.compare = compare_function::less_equal;
        }
        const bool uses_border = result.address_u == address_mode::clamp_border ||
                                 result.address_v == address_mode::clamp_border ||
                                 result.address_w == address_mode::clamp_border;
        if (!uses_border)
        {
            result.border = border_color::opaque_black;
        }
        return result;
    }

    sampler_descriptor texture_sampler_descriptor(const texture_descriptor& descriptor,
                                                  uint32_t mip_levels,
                                                  float texture_anisotropy,
                                                  float texture_lod_bias)
    {
        sampler_descriptor result{};
        result.min_filter = descriptor.min_filter;
        result.mag_filter = descriptor.mag_filter;
        result.mipmap = effective_mipmap_filter(mip_levels > 1, descriptor.mipmap_filter);
        result.address_u = descriptor.address_u;
        result.address_v = descriptor.address_v;
        result.address_w = descriptor.address_w;
        result.max_anisotropy = descriptor.anisotropic ? texture_anisotropy : 1.0f;
        result.lod_bias = descriptor.anisotropic ? texture_lod_bias : 0.0f;
        return result;
    }

    size_t hash_sampler(const sampler_descriptor& descriptor)
    {
        size_t seed = 0;
        hash_combine(seed, hash_enum(descriptor.min_filter));
        hash_combine(seed, hash_enum(descriptor.mag_filter));
        hash_combine(seed, hash_enum(descriptor.mipmap));
        hash_combine(seed, hash_enum(descriptor.address_u));
        hash_combine(seed, hash_enum(descriptor.address_v));
        hash_combine(seed, hash_enum(descriptor.address_w));
        hash_combine(seed, hash_float(descriptor.max_anisotropy));
        hash_combine(seed, hash_float(descriptor.lod_min_clamp));
        hash_combine(seed, hash_float(descriptor.lod_max_clamp));
        hash_combine(seed, hash_float(descriptor.lod_bias));
        hash_combine(seed, hash_enum(descriptor.border));
        hash_combine(seed, std::hash<bool>{}(descriptor.compare_enabled));
        hash_combine(seed, hash_enum(descriptor.compare));
        return seed;
    }
} // namespace rendering_engine::gpu
