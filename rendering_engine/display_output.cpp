// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/display_output.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine
{
    namespace
    {
        // SMPTE ST 2084's constants.
        constexpr float pq_m1 = 2610.0f / 16384.0f;
        constexpr float pq_m2 = 2523.0f / 4096.0f * 128.0f;
        constexpr float pq_c1 = 3424.0f / 4096.0f;
        constexpr float pq_c2 = 2413.0f / 4096.0f * 32.0f;
        constexpr float pq_c3 = 2392.0f / 4096.0f * 32.0f;

        // The gamma the post chain encodes the composition with (the
        // tonemap pass's encode), undone keeping values above 1.
        constexpr float composition_gamma = 2.2f;

        float decode_gamma(float value) noexcept
        {
            return std::pow(std::max(value, 0.0f), composition_gamma);
        }
    } // namespace

    gpu::display_encoding requested_display_encoding(hdr_output_mode mode,
                                                     const gpu::display_capabilities& capabilities) noexcept
    {
        switch (mode)
        {
        case hdr_output_mode::off:
            return gpu::display_encoding::sdr;
        case hdr_output_mode::automatic:
            if (!capabilities.hdr_enabled)
            {
                return gpu::display_encoding::sdr;
            }
            if (capabilities.hdr10)
            {
                return gpu::display_encoding::hdr10;
            }
            return capabilities.scrgb ? gpu::display_encoding::scrgb : gpu::display_encoding::sdr;
        case hdr_output_mode::hdr10:
            return gpu::display_encoding::hdr10;
        case hdr_output_mode::scrgb:
            return gpu::display_encoding::scrgb;
        }
        return gpu::display_encoding::sdr;
    }

    float resolve_paper_white(float setting, const gpu::display_capabilities& capabilities) noexcept
    {
        if (setting > 0.0f)
        {
            return setting;
        }
        return capabilities.sdr_white_nits > 0.0f ? capabilities.sdr_white_nits : default_paper_white_nits;
    }

    float resolve_hdr_peak(float setting, const gpu::display_capabilities& capabilities) noexcept
    {
        if (setting > 0.0f)
        {
            return setting;
        }
        return capabilities.peak_nits > 0.0f ? capabilities.peak_nits : default_hdr_peak_nits;
    }

    float hdr_headroom(float peak_nits, float paper_white_nits) noexcept
    {
        if (!(paper_white_nits > 0.0f))
        {
            return 1.0f;
        }
        return std::max(peak_nits / paper_white_nits, 1.0f);
    }

    core::math::vec3 hdr_tonemap(const core::math::vec3& exposed, tonemap_operator op, float headroom) noexcept
    {
        // The SDR curve per channel (tonemap.hlsl's aces_filmic and
        // reinhard), clamped to [0, 1].
        const auto curve = [op](float x)
        {
            float mapped = x;
            if (op == tonemap_operator::aces)
            {
                mapped = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
            }
            else if (op == tonemap_operator::reinhard)
            {
                mapped = x / (1.0f + x);
            }
            return std::clamp(mapped, 0.0f, 1.0f);
        };
        const core::math::vec3 sdr{curve(exposed.x), curve(exposed.y), curve(exposed.z)};
        const float brightest = std::max({sdr.x, sdr.y, sdr.z});
        if (!(headroom > 1.0f) || !(brightest > hdr_tonemap_knee))
        {
            return sdr;
        }
        const float past = (brightest - hdr_tonemap_knee) / (1.0f - hdr_tonemap_knee);
        return sdr * (1.0f + (headroom - 1.0f) * past * past / brightest);
    }

    float pq_encode(float nits) noexcept
    {
        const float y = std::clamp(nits / pq_peak_nits, 0.0f, 1.0f);
        const float ym1 = std::pow(y, pq_m1);
        return std::pow((pq_c1 + pq_c2 * ym1) / (1.0f + pq_c3 * ym1), pq_m2);
    }

    float pq_decode(float signal) noexcept
    {
        const float e = std::pow(std::clamp(signal, 0.0f, 1.0f), 1.0f / pq_m2);
        const float y = std::pow(std::max(e - pq_c1, 0.0f) / (pq_c2 - pq_c3 * e), 1.0f / pq_m1);
        return y * pq_peak_nits;
    }

    core::math::vec3 rec709_to_rec2020(const core::math::vec3& linear) noexcept
    {
        return core::math::vec3{0.6274040f * linear.x + 0.3292820f * linear.y + 0.0433136f * linear.z,
                                0.0690970f * linear.x + 0.9195400f * linear.y + 0.0113612f * linear.z,
                                0.0163916f * linear.x + 0.0880132f * linear.y + 0.8955950f * linear.z};
    }

    core::math::vec3 encode_for_display(const core::math::vec3& composed,
                                        gpu::display_encoding encoding,
                                        float paper_white_nits,
                                        bool swapchain_encodes_srgb) noexcept
    {
        if (encoding == gpu::display_encoding::sdr)
        {
            core::math::vec3 clamped{
                std::max(composed.x, 0.0f), std::max(composed.y, 0.0f), std::max(composed.z, 0.0f)};
            const float brightest = std::max(clamped.x, std::max(clamped.y, clamped.z));
            if (brightest > 1.0f)
            {
                clamped = clamped / brightest;
            }
            if (!swapchain_encodes_srgb)
            {
                return clamped;
            }
            return core::math::vec3{decode_gamma(clamped.x), decode_gamma(clamped.y), decode_gamma(clamped.z)};
        }
        const core::math::vec3 linear{decode_gamma(composed.x), decode_gamma(composed.y), decode_gamma(composed.z)};
        if (encoding == gpu::display_encoding::scrgb)
        {
            return linear * (paper_white_nits / scrgb_unit_nits);
        }
        const core::math::vec3 nits = rec709_to_rec2020(linear) * paper_white_nits;
        return core::math::vec3{pq_encode(nits.x), pq_encode(nits.y), pq_encode(nits.z)};
    }
} // namespace rendering_engine
