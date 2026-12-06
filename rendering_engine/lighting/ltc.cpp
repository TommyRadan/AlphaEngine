// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/ltc.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <core/math/constants.hpp>
#include <core/math/half.hpp>
#include <rendering_engine/lighting/ltc_tables.hpp>

namespace rendering_engine
{
    namespace math = core::math;

    namespace
    {
        // A table value, a half float as the GPU holds it.
        float table_value(const uint16_t* table, uint32_t x, uint32_t y, uint32_t channel)
        {
            return math::half_to_float(table[(static_cast<std::size_t>(y) * ltc_table_size + x) * 4 + channel]);
        }

        // A table bilinearly sampled at cell coordinates (fx, fy), clamped to its edges.
        math::vec4 bilinear(const uint16_t* table, float fx, float fy)
        {
            const float last = static_cast<float>(ltc_table_size - 1);
            fx = std::clamp(fx, 0.0f, last);
            fy = std::clamp(fy, 0.0f, last);
            const auto x0 = static_cast<uint32_t>(std::floor(fx));
            const auto y0 = static_cast<uint32_t>(std::floor(fy));
            const uint32_t x1 = std::min(x0 + 1, ltc_table_size - 1);
            const uint32_t y1 = std::min(y0 + 1, ltc_table_size - 1);
            const float tx = fx - static_cast<float>(x0);
            const float ty = fy - static_cast<float>(y0);
            float out[4];
            for (uint32_t c = 0; c < 4; ++c)
            {
                const float top = table_value(table, x0, y0, c) * (1.0f - tx) + table_value(table, x1, y0, c) * tx;
                const float bottom = table_value(table, x0, y1, c) * (1.0f - tx) + table_value(table, x1, y1, c) * tx;
                out[c] = top * (1.0f - ty) + bottom * ty;
            }
            return math::vec4{out[0], out[1], out[2], out[3]};
        }

        // The angle between two unit vectors over its sine, times the z of
        // their cross product: one edge's share of the clamped cosine's
        // integral over a polygon, times 2 pi.
        float integrate_edge(const math::vec3& a, const math::vec3& b)
        {
            const float cosine = std::clamp(math::dot(a, b), -1.0f, 1.0f);
            const float angle = std::acos(cosine);
            const float sine = std::sqrt(std::max(1.0f - cosine * cosine, 1e-7f));
            const float z = a.x * b.y - a.y * b.x;
            return z * (angle / sine);
        }

        // A tangent frame about @p normal with its first axis toward @p view;
        // any tangent when the view lies along the normal.
        void tangent_frame(const math::vec3& normal, const math::vec3& view, math::vec3& t1, math::vec3& t2)
        {
            math::vec3 along = view - normal * math::dot(view, normal);
            if (math::dot(along, along) < 1e-12f)
            {
                along = std::abs(normal.z) < 0.999f ? math::cross(normal, math::vec3{0.0f, 0.0f, 1.0f})
                                                    : math::cross(normal, math::vec3{1.0f, 0.0f, 0.0f});
            }
            t1 = math::normalize(along);
            t2 = math::cross(normal, t1);
        }

        float ggx_distribution(float n_dot_h, float roughness)
        {
            const float a = roughness * roughness;
            const float a2 = a * a;
            const float d = n_dot_h * n_dot_h * (a2 - 1.0f) + 1.0f;
            return a2 / (math::pi * d * d);
        }

        float schlick_ggx(float n_dot_x, float roughness)
        {
            const float r = roughness + 1.0f;
            const float k = r * r / 8.0f;
            return n_dot_x / (n_dot_x * (1.0f - k) + k);
        }
    } // namespace

    ltc_cell sample_ltc_tables(float roughness, float n_dot_v)
    {
        const float last = static_cast<float>(ltc_table_size - 1);
        const float fx = std::clamp(roughness, 0.0f, 1.0f) * last;
        const float fy = std::sqrt(std::max(1.0f - std::clamp(n_dot_v, 0.0f, 1.0f), 0.0f)) * last;
        ltc_cell cell;
        cell.inverse = bilinear(ltc_matrix_table, fx, fy);
        const math::vec4 magnitude = bilinear(ltc_magnitude_table, fx, fy);
        cell.magnitude = math::vec2{magnitude.x, magnitude.y};
        return cell;
    }

    float integrate_ltc_polygon(const math::vec3& position,
                                const math::vec3& normal,
                                const math::vec3& view,
                                const math::vec4& inverse,
                                const std::array<math::vec3, 4>& corners)
    {
        math::vec3 t1;
        math::vec3 t2;
        tangent_frame(normal, view, t1, t2);
        std::array<math::vec3, 4> local{};
        for (std::size_t i = 0; i < 4; ++i)
        {
            const math::vec3 d = corners[i] - position;
            const float x = math::dot(d, t1);
            const float y = math::dot(d, t2);
            const float z = math::dot(d, normal);
            local[i] = math::vec3{inverse.x * x + inverse.y * z, y, inverse.z * x + inverse.w * z};
        }
        // The polygon clipped to the upper hemisphere: at most one more
        // vertex than it had.
        std::array<math::vec3, 5> clipped{};
        std::size_t count = 0;
        for (std::size_t i = 0; i < 4; ++i)
        {
            const math::vec3& a = local[i];
            const math::vec3& b = local[(i + 1) % 4];
            if (a.z >= 0.0f)
            {
                clipped[count++] = a;
            }
            if ((a.z >= 0.0f) != (b.z >= 0.0f))
            {
                const float t = a.z / (a.z - b.z);
                clipped[count++] = a + (b - a) * t;
            }
        }
        if (count < 3)
        {
            return 0.0f;
        }
        float sum = 0.0f;
        for (std::size_t i = 0; i < count; ++i)
        {
            sum += integrate_edge(math::normalize(clipped[i]), math::normalize(clipped[(i + 1) % count]));
        }
        return sum / (2.0f * math::pi);
    }

    std::array<math::vec3, 4> rect_corners(const ltc_rect& rect)
    {
        return {rect.center - rect.half_x - rect.half_y,
                rect.center + rect.half_x - rect.half_y,
                rect.center + rect.half_x + rect.half_y,
                rect.center - rect.half_x + rect.half_y};
    }

    ltc_shading shade_rect_light(const math::vec3& position,
                                 const math::vec3& normal,
                                 const math::vec3& view,
                                 float roughness,
                                 const ltc_rect& rect)
    {
        ltc_shading shading;
        const math::vec3 facing = math::cross(rect.half_x, rect.half_y);
        if (!rect.two_sided && math::dot(position - rect.center, facing) <= 0.0f)
        {
            return shading;
        }
        const std::array<math::vec3, 4> corners = rect_corners(rect);
        shading.diffuse =
            std::abs(integrate_ltc_polygon(position, normal, view, math::vec4{1.0f, 0.0f, 0.0f, 1.0f}, corners));
        const ltc_cell cell = sample_ltc_tables(roughness, math::dot(normal, view));
        const float lobe = std::abs(integrate_ltc_polygon(position, normal, view, cell.inverse, corners));
        shading.specular = lobe * cell.magnitude.x;
        shading.specular_fresnel = lobe * cell.magnitude.y;
        return shading;
    }

    ltc_shading integrate_rect_light(const math::vec3& position,
                                     const math::vec3& normal,
                                     const math::vec3& view,
                                     float roughness,
                                     const ltc_rect& rect,
                                     uint32_t steps)
    {
        ltc_shading shading;
        const math::vec3 facing = math::cross(rect.half_x, rect.half_y);
        const float area = 4.0f * math::length(facing);
        const math::vec3 light_normal = math::normalize(facing);
        const float n_dot_v = std::max(math::dot(normal, view), 1e-4f);
        const float cell_area = area / static_cast<float>(steps * steps);
        double diffuse = 0.0;
        double specular = 0.0;
        double specular_fresnel = 0.0;
        for (uint32_t j = 0; j < steps; ++j)
        {
            for (uint32_t i = 0; i < steps; ++i)
            {
                const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(steps) * 2.0f - 1.0f;
                const float v = (static_cast<float>(j) + 0.5f) / static_cast<float>(steps) * 2.0f - 1.0f;
                const math::vec3 point = rect.center + rect.half_x * u + rect.half_y * v;
                const math::vec3 to_light = point - position;
                const float distance2 = math::dot(to_light, to_light);
                const math::vec3 l = to_light / std::sqrt(distance2);
                const float n_dot_l = math::dot(normal, l);
                float emit = -math::dot(light_normal, l);
                if (rect.two_sided)
                {
                    emit = std::abs(emit);
                }
                if (n_dot_l <= 0.0f || emit <= 0.0f)
                {
                    continue;
                }
                const float solid_angle = emit * cell_area / distance2;
                diffuse += n_dot_l / math::pi * solid_angle;
                const math::vec3 h = math::normalize(l + view);
                const float n_dot_h = std::max(math::dot(normal, h), 0.0f);
                const float v_dot_h = std::clamp(math::dot(view, h), 0.0f, 1.0f);
                const float f = ggx_distribution(n_dot_h, roughness) * schlick_ggx(n_dot_v, roughness) *
                                schlick_ggx(n_dot_l, roughness) / (4.0f * n_dot_v * n_dot_l);
                const float lobe = f * n_dot_l * solid_angle;
                specular += lobe;
                specular_fresnel += lobe * std::pow(1.0f - v_dot_h, 5.0f);
            }
        }
        shading.diffuse = static_cast<float>(diffuse);
        shading.specular = static_cast<float>(specular);
        shading.specular_fresnel = static_cast<float>(specular_fresnel);
        return shading;
    }
} // namespace rendering_engine
