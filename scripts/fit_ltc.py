#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Fits the linearly transformed cosine (LTC) tables of the engine's GGX
specular BRDF and writes them as a C++ header.

An LTC (Heitz, Dupuy, Hill and Neubelt, "Real-Time Polygonal-Light Shading
with Linearly Transformed Cosines", ACM Transactions on Graphics 35(4), 2016)
is a clamped cosine distribution transformed by a 3x3 matrix M: its
integral over a polygon is the clamped cosine's integral over the polygon
transformed by the inverse of M, which has a closed form. Fitting M to a
BRDF lobe, per view angle and roughness, turns the BRDF's integral over a
polygonal light into that closed form.

The BRDF fitted is the one the engine's lit materials use for punctual
lights (shaders/include/brdf.hlsli): the GGX distribution with
alpha = roughness^2 and Schlick-GGX visibility with the direct-lighting
remap k = (roughness + 1)^2 / 8, without its Fresnel factor. The view lies
in the xz plane of the shading frame, V = (sin theta, 0, cos theta). For
each cell the lobe f(L) cos(theta_L), normalised by its integral, is fitted
by M = [X Y Z] [[m00, 0, m02], [0, m11, 0], [0, 0, 1]], Z a direction in
the xz plane at angle phi from the normal and Y the frame's y axis: four
parameters, as many as Heitz et al.'s isotropic matrices have. The fit
minimises the cubed difference between the two distributions over samples
drawn from both, as their fitting code does, with a Nelder-Mead search
started from the neighbouring cell's result and from an isotropic lobe
about the BRDF's mean direction, keeping the better.

Two tables of 64 x 64 cells are written, indexed by roughness along x
(x / 63) and by sqrt(1 - cos theta) along y (y / 63):

- the inverse of M divided by its middle element, as (m00, m02, m20, m22)
  of the matrix [[m00, 0, m02], [0, 1, 0], [m20, 0, m22]];
- the lobe's integral without Fresnel and its integral weighted by
  (1 - V.H)^5, so that the integral with Schlick's Fresnel is
  F0 * x + (1 - F0) * y; z and w are 0.

The fit is deterministic: its samples are a fixed Hammersley set and its
search has no random element, so the same NumPy version writes the same
file. It needs Python 3 and NumPy, and takes several minutes.

Usage: fit_ltc.py <output header>
"""

import math
import sys

import numpy as np

SIZE = 64
SAMPLES = 1024
MIN_ROUGHNESS = 0.05
MAX_COS_THETA_CLAMP = 1e-3


def hammersley(count):
    i = np.arange(count, dtype=np.uint32)
    bits = i.copy()
    bits = ((bits << 16) | (bits >> 16)) & 0xFFFFFFFF
    bits = ((bits & 0x55555555) << 1) | ((bits & 0xAAAAAAAA) >> 1)
    bits = ((bits & 0x33333333) << 2) | ((bits & 0xCCCCCCCC) >> 2)
    bits = ((bits & 0x0F0F0F0F) << 4) | ((bits & 0xF0F0F0F0) >> 4)
    bits = ((bits & 0x00FF00FF) << 8) | ((bits & 0xFF00FF00) >> 8)
    return (i + 0.5) / count, bits.astype(np.float64) / 4294967296.0


U1, U2 = hammersley(SAMPLES)


def ggx_d(n_dot_h, alpha):
    a2 = alpha * alpha
    d = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0
    return a2 / (math.pi * d * d)


def schlick_g1(n_dot_x, roughness):
    k = (roughness + 1.0) ** 2 / 8.0
    return n_dot_x / (n_dot_x * (1.0 - k) + k)


def brdf_cos(view, light, roughness):
    """The BRDF times the light's cosine, without Fresnel, and V.H."""
    alpha = roughness * roughness
    n_dot_l = light[:, 2]
    n_dot_v = view[2]
    half = light + view
    half /= np.linalg.norm(half, axis=1, keepdims=True)
    n_dot_h = np.clip(half[:, 2], 0.0, 1.0)
    v_dot_h = np.clip(half @ view, 0.0, 1.0)
    value = ggx_d(n_dot_h, alpha) * schlick_g1(n_dot_v, roughness) * schlick_g1(np.maximum(n_dot_l, 0.0), roughness)
    value = value / (4.0 * n_dot_v)
    value = np.where(n_dot_l > 0.0, value, 0.0)
    return value, v_dot_h


def sample_brdf(view, roughness):
    """Directions drawn from the GGX distribution of normals, reflected
    about the view, with their density."""
    alpha = roughness * roughness
    cos_h = np.sqrt((1.0 - U1) / (1.0 + (alpha * alpha - 1.0) * U1))
    sin_h = np.sqrt(np.maximum(1.0 - cos_h * cos_h, 0.0))
    phi = 2.0 * math.pi * U2
    half = np.stack([sin_h * np.cos(phi), sin_h * np.sin(phi), cos_h], axis=1)
    v_dot_h = half @ view
    light = 2.0 * v_dot_h[:, None] * half - view[None, :]
    pdf = ggx_d(cos_h, alpha) * cos_h / (4.0 * np.maximum(np.abs(v_dot_h), 1e-9))
    return light, pdf


def ltc_matrix(params, frame):
    m00, m11, m02 = params[0], params[1], params[2]  # params[3], phi, is in the frame
    shape = np.array([[m00, 0.0, m02], [0.0, m11, 0.0], [0.0, 0.0, 1.0]])
    return frame @ shape


def ltc_eval(m_inv, det_inv, light):
    """The LTC's density in direction @p light."""
    original = light @ m_inv.T
    length = np.linalg.norm(original, axis=1)
    cosine = np.maximum(original[:, 2] / length, 0.0)
    return cosine / math.pi * abs(det_inv) / (length ** 3)


def sample_ltc(m):
    """Directions drawn from the LTC: cosine samples transformed by M."""
    r = np.sqrt(U1)
    phi = 2.0 * math.pi * U2
    cosine = np.stack([r * np.cos(phi), r * np.sin(phi), np.sqrt(np.maximum(1.0 - U1, 0.0))], axis=1)
    light = cosine @ m.T
    return light / np.linalg.norm(light, axis=1, keepdims=True)


def lobe_moments(view, roughness):
    """The lobe's integral without and with the Fresnel weight, and its
    mean direction."""
    light, pdf = sample_brdf(view, roughness)
    value, v_dot_h = brdf_cos(view, light, roughness)
    weight = np.where(pdf > 0.0, value / np.maximum(pdf, 1e-12), 0.0)
    norm = weight.mean()
    fresnel = (weight * (1.0 - v_dot_h) ** 5).mean()
    mean = (weight[:, None] * light).sum(axis=0)
    mean[1] = 0.0
    mean /= max(np.linalg.norm(mean), 1e-12)
    return norm, fresnel, mean


def fit_error(params, view, roughness, norm):
    m00, m11 = params[0], params[1]
    if m00 <= 1e-5 or m11 <= 1e-5:
        return 1e30
    m = ltc_matrix(params, frame_at(params[3]))
    det = np.linalg.det(m)
    if abs(det) < 1e-12:
        return 1e30
    m_inv = np.linalg.inv(m)
    det_inv = 1.0 / det
    error = 0.0
    # Half the samples from the LTC, half from the BRDF, weighted by the
    # density of both (multiple importance sampling's balance heuristic).
    for light, pdf_brdf_given in ((sample_ltc(m), None), sample_brdf(view, roughness)):
        value, _ = brdf_cos(view, light, roughness)
        target = value / norm
        ltc = ltc_eval(m_inv, det_inv, light)
        if pdf_brdf_given is None:
            _, pdf_b = brdf_pdf(view, light, roughness)
        else:
            pdf_b = pdf_brdf_given
        pdf_l = ltc
        diff = np.abs(target - ltc)
        error += (diff ** 3 / np.maximum(pdf_b + pdf_l, 1e-12)).mean()
    return error


def brdf_pdf(view, light, roughness):
    alpha = roughness * roughness
    half = light + view
    half /= np.linalg.norm(half, axis=1, keepdims=True)
    n_dot_h = np.clip(half[:, 2], 0.0, 1.0)
    v_dot_h = np.abs(half @ view)
    return None, ggx_d(n_dot_h, alpha) * n_dot_h / (4.0 * np.maximum(v_dot_h, 1e-9))


def nelder_mead(function, start, step, iterations=400, tolerance=1e-7):
    """A plain Nelder-Mead simplex search; deterministic."""
    dims = len(start)
    simplex = [np.array(start, dtype=np.float64)]
    for i in range(dims):
        point = np.array(start, dtype=np.float64)
        point[i] += step[i]
        simplex.append(point)
    values = [function(p) for p in simplex]
    for _ in range(iterations):
        order = np.argsort(values, kind="stable")
        simplex = [simplex[i] for i in order]
        values = [values[i] for i in order]
        if abs(values[-1] - values[0]) <= tolerance * (abs(values[0]) + 1e-12):
            break
        centroid = np.mean(simplex[:-1], axis=0)
        reflected = centroid + (centroid - simplex[-1])
        f_reflected = function(reflected)
        if f_reflected < values[0]:
            expanded = centroid + 2.0 * (centroid - simplex[-1])
            f_expanded = function(expanded)
            if f_expanded < f_reflected:
                simplex[-1], values[-1] = expanded, f_expanded
            else:
                simplex[-1], values[-1] = reflected, f_reflected
        elif f_reflected < values[-2]:
            simplex[-1], values[-1] = reflected, f_reflected
        else:
            contracted = centroid + 0.5 * (simplex[-1] - centroid)
            f_contracted = function(contracted)
            if f_contracted < values[-1]:
                simplex[-1], values[-1] = contracted, f_contracted
            else:
                for i in range(1, len(simplex)):
                    simplex[i] = simplex[0] + 0.5 * (simplex[i] - simplex[0])
                    values[i] = function(simplex[i])
    best = int(np.argmin(values))
    return simplex[best]


def search_to_params(search):
    """The search runs over (ln m00, ln m11, m02 / m00, phi), so that a step
    means the same for a sharp lobe as for a wide one."""
    m00 = math.exp(search[0])
    return [m00, math.exp(search[1]), search[2] * m00, search[3]]


def params_to_search(params):
    return [math.log(max(params[0], 1e-6)), math.log(max(params[1], 1e-6)), params[2] / max(params[0], 1e-6), params[3]]


def frame_at(phi):
    """The frame whose z axis lies in the xz plane at angle phi from the
    normal, toward +x for a positive phi."""
    z = np.array([math.sin(phi), 0.0, math.cos(phi)])
    y = np.array([0.0, 1.0, 0.0])
    return np.stack([np.cross(y, z), y, z], axis=1)


def fit_cell(roughness, cos_theta, start):
    sin_theta = math.sqrt(max(1.0 - cos_theta * cos_theta, 0.0))
    view = np.array([sin_theta, 0.0, cos_theta])
    norm, fresnel, mean = lobe_moments(view, roughness)
    objective = lambda q: fit_error(search_to_params(q), view, roughness, norm)
    # From the neighbouring cell's result and from an isotropic lobe of the
    # cell's own width about the BRDF's mean direction, keeping the better.
    alpha = roughness * roughness
    candidates = [[alpha, alpha, 0.0, math.atan2(mean[0], mean[2])]]
    if start is not None:
        candidates.insert(0, start)
    best, best_error = None, None
    for candidate in candidates:
        found = nelder_mead(
            objective, params_to_search(candidate), [0.3, 0.3, 0.1, 0.05], iterations=1500, tolerance=1e-10
        )
        error = objective(found)
        if best_error is None or error < best_error:
            best, best_error = found, error
    params = search_to_params(best)
    m = ltc_matrix(params, frame_at(params[3]))
    m_inv = np.linalg.inv(m)
    m_inv /= m_inv[1, 1]
    return params, (m_inv[0, 0], m_inv[0, 2], m_inv[2, 0], m_inv[2, 2]), (norm, fresnel)


def fit_tables(progress=True):
    matrices = np.zeros((SIZE, SIZE, 4))
    magnitudes = np.zeros((SIZE, SIZE, 4))
    start = None
    # From the roughest lobe to the sharpest, and from the view along the
    # normal to the grazing one, each cell starting from its neighbour.
    for x in range(SIZE - 1, -1, -1):
        roughness = max(x / (SIZE - 1), MIN_ROUGHNESS)
        row_start = None
        for y in range(SIZE):
            t = y / (SIZE - 1)
            cos_theta = max(1.0 - t * t, MAX_COS_THETA_CLAMP)
            params, inverse, magnitude = fit_cell(roughness, cos_theta, start)
            start = list(params)
            if y == 0:
                row_start = list(params)
            matrices[y, x] = inverse
            magnitudes[y, x] = (magnitude[0], magnitude[1], 0.0, 0.0)
        if progress:
            print(f"roughness {roughness:.3f} fitted", file=sys.stderr)
        start = row_start
    return matrices, magnitudes


def write_header(path, matrices, magnitudes):
    def table(name, data):
        # Half floats, as the GPU holds the tables: the bit patterns,
        # rounded to nearest even by NumPy.
        bits = data.astype(np.float16).view(np.uint16).reshape(-1)
        lines = [f"    inline constexpr uint16_t {name}[ltc_table_size * ltc_table_size * 4] = {{"]
        for i in range(0, len(bits), 12):
            lines.append("        " + ", ".join(f"0x{int(b):04x}" for b in bits[i : i + 12]) + ",")
        lines.append("    };")
        return "\n".join(lines)

    text = f"""// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ltc_tables.hpp
 * @brief The linearly transformed cosine tables of the engine's GGX
 *        specular BRDF, written by scripts/fit_ltc.py; do not edit.
 *
 * See scripts/fit_ltc.py for the fit (Heitz et al. 2016) and the layout:
 * each table holds @ref ltc_table_size squared RGBA cells, row by row, x
 * the roughness (x / 63) and y sqrt(1 - cos theta) (y / 63), each channel
 * the bit pattern of a half float, as the GPU holds it.
 */

#pragma once

#include <cstdint>

namespace rendering_engine
{{
    /** @brief The side of each LTC table, in cells. */
    inline constexpr uint32_t ltc_table_size = {SIZE};

    // clang-format off
    /** @brief Each cell's inverse transform, (m00, m02, m20, m22) of [[m00, 0, m02], [0, 1, 0], [m20, 0, m22]]. */
{table("ltc_matrix_table", matrices)}

    /** @brief Each cell's lobe integral without Fresnel (x) and weighted by (1 - V.H)^5 (y). */
{table("ltc_magnitude_table", magnitudes)}
    // clang-format on
}} // namespace rendering_engine
"""
    with open(path, "w", newline="\n") as f:
        f.write(text)


def main():
    if len(sys.argv) != 2:
        print(__doc__.split("\n\n")[-1], file=sys.stderr)
        return 2
    matrices, magnitudes = fit_tables()
    write_header(sys.argv[1], matrices, magnitudes)
    return 0


if __name__ == "__main__":
    sys.exit(main())
