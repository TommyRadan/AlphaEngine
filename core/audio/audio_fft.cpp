// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_fft.hpp>

#include <cmath>
#include <stdexcept>
#include <utility>

namespace core
{
    namespace
    {
        constexpr double k_two_pi = 6.283185307179586476925286766559;

        bool is_power_of_two(std::size_t value) noexcept
        {
            return value != 0 && (value & (value - 1)) == 0;
        }
    } // namespace

    real_fft::real_fft(std::size_t size) : m_size{size}
    {
        if (size < 4 || !is_power_of_two(size))
        {
            throw std::invalid_argument("core::real_fft: the size must be a power of two of at least 4");
        }
        const std::size_t half = size / 2;
        m_twiddles.resize(half / 2);
        for (std::size_t k = 0; k < m_twiddles.size(); ++k)
        {
            const double angle = -k_two_pi * static_cast<double>(k) / static_cast<double>(half);
            m_twiddles[k] = {static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle))};
        }
        m_unpack.resize(half + 1);
        for (std::size_t k = 0; k <= half; ++k)
        {
            const double angle = -k_two_pi * static_cast<double>(k) / static_cast<double>(size);
            m_unpack[k] = {static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle))};
        }
        m_reversed.resize(half);
        std::size_t bits = 0;
        while ((std::size_t{1} << bits) < half)
        {
            ++bits;
        }
        for (std::size_t i = 0; i < half; ++i)
        {
            std::size_t reversed = 0;
            for (std::size_t bit = 0; bit < bits; ++bit)
            {
                if ((i & (std::size_t{1} << bit)) != 0)
                {
                    reversed |= std::size_t{1} << (bits - 1 - bit);
                }
            }
            m_reversed[i] = reversed;
        }
        m_scratch.resize(half);
    }

    void real_fft::transform(std::complex<float>* data, bool inverse) noexcept
    {
        const std::size_t half = m_size / 2;
        for (std::size_t i = 0; i < half; ++i)
        {
            const std::size_t j = m_reversed[i];
            if (i < j)
            {
                std::swap(data[i], data[j]);
            }
        }
        for (std::size_t length = 2; length <= half; length *= 2)
        {
            const std::size_t step = half / length;
            const std::size_t span = length / 2;
            for (std::size_t start = 0; start < half; start += length)
            {
                for (std::size_t k = 0; k < span; ++k)
                {
                    const std::complex<float> twiddle =
                        inverse ? std::conj(m_twiddles[k * step]) : m_twiddles[k * step];
                    const std::complex<float> odd = data[start + k + span] * twiddle;
                    data[start + k + span] = data[start + k] - odd;
                    data[start + k] += odd;
                }
            }
        }
    }

    void real_fft::forward(const float* in, std::complex<float>* out) noexcept
    {
        const std::size_t half = m_size / 2;
        // The even samples as the real parts and the odd ones as the
        // imaginary parts of one sequence of half the size.
        for (std::size_t k = 0; k < half; ++k)
        {
            m_scratch[k] = {in[2 * k], in[2 * k + 1]};
        }
        transform(m_scratch.data(), false);
        // Each bin from the halves' spectra: the even samples' plus the odd
        // ones' turned by the bin's twiddle.
        for (std::size_t k = 0; k <= half; ++k)
        {
            // The halves' spectra repeat every half: bin half is bin 0.
            const std::complex<float> z = m_scratch[k == half ? 0 : k];
            const std::complex<float> mirror = std::conj(m_scratch[k == 0 ? 0 : half - k]);
            const std::complex<float> even = 0.5f * (z + mirror);
            const std::complex<float> odd = std::complex<float>{0.0f, -0.5f} * (z - mirror);
            out[k] = even + m_unpack[k] * odd;
        }
    }

    void real_fft::inverse(const std::complex<float>* in, float* out) noexcept
    {
        const std::size_t half = m_size / 2;
        for (std::size_t k = 0; k < half; ++k)
        {
            const std::complex<float> bin = in[k];
            const std::complex<float> mirror = std::conj(in[half - k]);
            const std::complex<float> even = 0.5f * (bin + mirror);
            const std::complex<float> odd = 0.5f * (bin - mirror) * std::conj(m_unpack[k]);
            m_scratch[k] = even + std::complex<float>{0.0f, 1.0f} * odd;
        }
        transform(m_scratch.data(), true);
        const float scale = 1.0f / static_cast<float>(half);
        for (std::size_t k = 0; k < half; ++k)
        {
            out[2 * k] = m_scratch[k].real() * scale;
            out[2 * k + 1] = m_scratch[k].imag() * scale;
        }
    }
} // namespace core
