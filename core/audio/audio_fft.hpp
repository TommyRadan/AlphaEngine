// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_fft.hpp
 * @brief A fast Fourier transform of real signals, for the mixer's
 *        convolution: a power-of-two size, its twiddles and bit-reversal
 *        table made once, then transforms that allocate nothing.
 */

#pragma once

#include <complex>
#include <cstddef>
#include <vector>

#include <core/export.hpp>

namespace core
{
    /**
     * @brief The discrete Fourier transform of @ref size real samples and
     *        back, by a radix-2 complex transform of half the size on the
     *        even and odd samples packed as one complex sequence.
     *
     * @ref forward gives the @ref bins non-redundant bins (0 to size / 2),
     * unscaled; @ref inverse takes them back to the samples, scaled by
     * 1 / size, so a forward and an inverse transform return the input.
     * Neither allocates, and one instance may be used from one thread at a
     * time (its scratch is its own).
     */
    class ALPHA_API real_fft
    {
    public:
        /** @brief A transform of @p size samples, a power of two of at least 4. */
        explicit real_fft(std::size_t size);

        /** @brief The samples a transform takes. */
        std::size_t size() const noexcept
        {
            return m_size;
        }

        /** @brief The bins a transform gives: size / 2 + 1. */
        std::size_t bins() const noexcept
        {
            return m_size / 2 + 1;
        }

        /** @brief The spectrum of the @ref size samples of @p in, into the @ref bins bins of @p out. */
        void forward(const float* in, std::complex<float>* out) noexcept;

        /** @brief The @ref size samples, into @p out, whose spectrum is the @ref bins bins of @p in. */
        void inverse(const std::complex<float>* in, float* out) noexcept;

    private:
        // The complex transform of half the size, in place: forward with
        // exp(-2 pi i k / half), or inverse, unscaled.
        void transform(std::complex<float>* data, bool inverse) noexcept;

        std::size_t m_size;
        // The half-size transform's twiddles, exp(-2 pi i k / half) for k below half / 2.
        std::vector<std::complex<float>> m_twiddles;
        // exp(-2 pi i k / size) for k up to half: unpacking the halves into the full spectrum.
        std::vector<std::complex<float>> m_unpack;
        std::vector<std::size_t> m_reversed;
        std::vector<std::complex<float>> m_scratch;
    };
} // namespace core
