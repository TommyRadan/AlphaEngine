// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// How the air of the atmosphere spreads the light it scatters, by the cosine
// between the light and the view: the GPU twins of rayleigh_phase and
// mie_phase in rendering_engine/lighting/atmosphere.hpp.
#ifndef AE_ATMOSPHERE_PHASE_HLSLI
#define AE_ATMOSPHERE_PHASE_HLSLI

#include "include/constants.hlsli"

float rayleigh_phase(float cosTheta)
{
    return 3.0 / (16.0 * PI) * (1.0 + cosTheta * cosTheta);
}

float mie_phase(float cosTheta, float g)
{
    float g2 = g * g;
    float denominator = max(1.0 + g2 - 2.0 * g * cosTheta, 1e-6);
    return 3.0 / (8.0 * PI) * (1.0 - g2) * (1.0 + cosTheta * cosTheta) / ((2.0 + g2) * denominator * sqrt(denominator));
}

#endif // AE_ATMOSPHERE_PHASE_HLSLI
