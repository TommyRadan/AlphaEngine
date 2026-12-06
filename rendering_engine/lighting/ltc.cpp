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

        // A direction in the frame (t1, t2, normal) transformed by the
        // inverse transform (m00, m02, m20, m22).
        math::vec3 to_cosine_frame(const math::vec3& d,
                                   const math::vec3& t1,
                                   const math::vec3& t2,
                                   const math::vec3& normal,
                                   const math::vec4& inverse)
        {
            const float x = math::dot(d, t1);
            const float y = math::dot(d, t2);
            const float z = math::dot(d, normal);
            return math::vec3{inverse.x * x + inverse.y * z, y, inverse.z * x + inverse.w * z};
        }

        // The roots of c0 + c1 x + c2 x^2 + c3 x^3 with three real roots,
        // returned with the middle one second (Blinn, "How to Solve a Cubic
        // Equation, Part 5", 2007, as Heitz and Hill use it).
        math::vec3 solve_cubic(float c0, float c1, float c2, float c3)
        {
            c0 /= c3;
            c1 /= c3;
            c2 /= c3;
            c1 /= 3.0f;
            c2 /= 3.0f;
            const float a = 1.0f;
            const float b = c2;
            const float c = c1;
            const float d = c0;
            const math::vec3 delta{-c2 * c2 + c1, -c1 * c2 + c0, c2 * c0 - c1 * c1};
            const float discriminant = std::max(4.0f * delta.x * delta.z - delta.y * delta.y, 0.0f);

            const float d_a = -2.0f * b * delta.x + delta.y;
            float theta = std::atan2(std::sqrt(discriminant), -d_a) / 3.0f;
            const float x1a = 2.0f * std::sqrt(std::max(-delta.x, 0.0f)) * std::cos(theta);
            const float x3a = 2.0f * std::sqrt(std::max(-delta.x, 0.0f)) * std::cos(theta + 2.0f / 3.0f * math::pi);
            const float xl = (x1a + x3a) > 2.0f * b ? x1a : x3a;
            const math::vec2 xlc{xl - b, a};

            const float d_d = -d * delta.y + 2.0f * c * delta.z;
            theta = std::atan2(d * std::sqrt(discriminant), -d_d) / 3.0f;
            const float x1d = 2.0f * std::sqrt(std::max(-delta.z, 0.0f)) * std::cos(theta);
            const float x3d = 2.0f * std::sqrt(std::max(-delta.z, 0.0f)) * std::cos(theta + 2.0f / 3.0f * math::pi);
            const float xs = (x1d + x3d) < 2.0f * c ? x1d : x3d;
            const math::vec2 xsc{-d, xs + c};

            const float e = xlc.y * xsc.y;
            const float f = -xlc.x * xsc.y - xlc.y * xsc.x;
            const float g = xlc.x * xsc.x;
            const math::vec2 xmc{c * f - b * g, -b * f + c * e};
            math::vec3 root{xsc.x / xsc.y, xmc.x / xmc.y, xlc.x / xlc.y};
            if (root.x < root.y && root.x < root.z)
            {
                root = math::vec3{root.y, root.x, root.z};
            }
            else if (root.z < root.x && root.z < root.y)
            {
                root = math::vec3{root.x, root.z, root.y};
            }
            return root;
        }

        // The clamped cosine's integral (over pi) over a spherical cap whose
        // sine squared of its half-angle is @p sin2 and whose axis makes the
        // cosine @p cos_theta with the normal, clipped to the horizon
        // (Snyder, "Area Light Sources for Real-Time Graphics", 1996).
        float clipped_sphere_integral(float cos_theta, float sin2)
        {
            sin2 = std::clamp(sin2, 1e-7f, 1.0f - 1e-7f);
            cos_theta = std::clamp(cos_theta, -1.0f, 1.0f);
            if (cos_theta * cos_theta > sin2)
            {
                return std::max(sin2 * cos_theta, 0.0f);
            }
            const float sin_theta = std::sqrt(std::max(1.0f - cos_theta * cos_theta, 0.0f));
            const float x = std::sqrt(1.0f / sin2 - 1.0f);
            const float y = std::clamp(-x * cos_theta / std::max(sin_theta, 1e-7f), -1.0f, 1.0f);
            const float sin_theta_y = sin_theta * std::sqrt(1.0f - y * y);
            const float integral = (cos_theta * std::acos(y) - x * sin_theta_y) * sin2 + std::atan(sin_theta_y / x);
            return std::max(integral / math::pi, 0.0f);
        }

        // The ellipse centred on @p center with axes @p v1 and @p v2, all in
        // the cosine's frame: its clamped cosine integral through the
        // spherical cap of the same form factor.
        float integrate_ellipse(math::vec3 center, math::vec3 v1, math::vec3 v2)
        {
            const float d11 = math::dot(v1, v1);
            const float d22 = math::dot(v2, v2);
            const float d12 = math::dot(v1, v2);
            float a = 0.0f;
            float b = 0.0f;
            if (std::abs(d12) / std::sqrt(d11 * d22) > 1e-4f)
            {
                // The axes are not at right angles: the ellipse's principal
                // axes from the eigenvectors of its 2 x 2 form.
                const float trace = d11 + d22;
                const float det = std::sqrt(std::max(d11 * d22 - d12 * d12, 0.0f));
                const float u = 0.5f * std::sqrt(std::max(trace - 2.0f * det, 0.0f));
                const float v = 0.5f * std::sqrt(trace + 2.0f * det);
                const float e_max = (u + v) * (u + v);
                const float e_min = (u - v) * (u - v);
                math::vec3 major;
                math::vec3 minor;
                if (d11 > d22)
                {
                    major = v1 * d12 + v2 * (e_max - d11);
                    minor = v1 * d12 + v2 * (e_min - d11);
                }
                else
                {
                    major = v2 * d12 + v1 * (e_max - d22);
                    minor = v2 * d12 + v1 * (e_min - d22);
                }
                a = 1.0f / e_max;
                b = 1.0f / std::max(e_min, 1e-12f);
                v1 = math::normalize(major);
                v2 = math::normalize(minor);
            }
            else
            {
                a = 1.0f / d11;
                b = 1.0f / d22;
                v1 = v1 * std::sqrt(a);
                v2 = v2 * std::sqrt(b);
            }
            math::vec3 v3 = math::cross(v1, v2);
            if (math::dot(center, v3) < 0.0f)
            {
                v3 = -v3;
            }
            const float distance = math::dot(v3, center);
            if (distance < 1e-7f)
            {
                return 0.0f;
            }
            const float x0 = math::dot(v1, center) / distance;
            const float y0 = math::dot(v2, center) / distance;
            a *= distance * distance;
            b *= distance * distance;
            const float c0 = a * b;
            const float c1 = a * b * (1.0f + x0 * x0 + y0 * y0) - a - b;
            const float c2 = 1.0f - a * (1.0f + x0 * x0) - b * (1.0f + y0 * y0);
            const math::vec3 roots = solve_cubic(c0, c1, c2, 1.0f);
            const math::vec3 mean_local{a * x0 / (a - roots.y), b * y0 / (b - roots.y), 1.0f};
            const math::vec3 mean = math::normalize(v1 * mean_local.x + v2 * mean_local.y + v3 * mean_local.z);
            const float l1 = std::sqrt(std::max(-roots.y / roots.z, 0.0f));
            const float l2 = std::sqrt(std::max(-roots.y / roots.x, 0.0f));
            const float form_factor = l1 * l2 / std::sqrt((1.0f + l1 * l1) * (1.0f + l2 * l2));
            return clipped_sphere_integral(mean.z, form_factor);
        }

        // The rect, disc and tube references' sum: one element of an
        // emitter's surface, at @p point facing @p emit_normal with @p area,
        // seen from the surface point.
        struct direct_sum
        {
            double diffuse{0.0};
            double specular{0.0};
            double specular_fresnel{0.0};

            void add(const math::vec3& position,
                     const math::vec3& normal,
                     const math::vec3& view,
                     float n_dot_v,
                     float roughness,
                     const math::vec3& point,
                     const math::vec3& emit_normal,
                     bool two_sided,
                     float area)
            {
                const math::vec3 to_light = point - position;
                const float distance2 = math::dot(to_light, to_light);
                const math::vec3 l = to_light / std::sqrt(distance2);
                const float n_dot_l = math::dot(normal, l);
                float emit = -math::dot(emit_normal, l);
                if (two_sided)
                {
                    emit = std::abs(emit);
                }
                if (n_dot_l <= 0.0f || emit <= 0.0f)
                {
                    return;
                }
                const float solid_angle = emit * area / distance2;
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

            ltc_shading result() const
            {
                ltc_shading shading;
                shading.diffuse = static_cast<float>(diffuse);
                shading.specular = static_cast<float>(specular);
                shading.specular_fresnel = static_cast<float>(specular_fresnel);
                return shading;
            }
        };

        // The diffuse integral of an emitter from @p integrate with the
        // identity transform, and its specular one with the LTC cell of
        // the surface's roughness and N.V, split by the cell's magnitudes.
        template<typename Integrate>
        ltc_shading shade_with(const math::vec3& normal, const math::vec3& view, float roughness, Integrate integrate)
        {
            ltc_shading shading;
            shading.diffuse = integrate(math::vec4{1.0f, 0.0f, 0.0f, 1.0f});
            const ltc_cell cell = sample_ltc_tables(roughness, math::dot(normal, view));
            const float lobe = integrate(cell.inverse);
            shading.specular = lobe * cell.magnitude.x;
            shading.specular_fresnel = lobe * cell.magnitude.y;
            return shading;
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
        const math::vec3 facing = math::cross(rect.half_x, rect.half_y);
        const float area = 4.0f * math::length(facing);
        const math::vec3 light_normal = math::normalize(facing);
        const float n_dot_v = std::max(math::dot(normal, view), 1e-4f);
        const float cell_area = area / static_cast<float>(steps * steps);
        direct_sum sum;
        for (uint32_t j = 0; j < steps; ++j)
        {
            for (uint32_t i = 0; i < steps; ++i)
            {
                const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(steps) * 2.0f - 1.0f;
                const float v = (static_cast<float>(j) + 0.5f) / static_cast<float>(steps) * 2.0f - 1.0f;
                const math::vec3 point = rect.center + rect.half_x * u + rect.half_y * v;
                sum.add(position, normal, view, n_dot_v, roughness, point, light_normal, rect.two_sided, cell_area);
            }
        }
        return sum.result();
    }

    float integrate_ltc_disc(const math::vec3& position,
                             const math::vec3& normal,
                             const math::vec3& view,
                             const math::vec4& inverse,
                             const ltc_disc& disc)
    {
        if (!disc.two_sided && math::dot(position - disc.center, math::cross(disc.half_x, disc.half_y)) <= 0.0f)
        {
            return 0.0f;
        }
        math::vec3 t1;
        math::vec3 t2;
        tangent_frame(normal, view, t1, t2);
        return integrate_ellipse(to_cosine_frame(disc.center - position, t1, t2, normal, inverse),
                                 to_cosine_frame(disc.half_x, t1, t2, normal, inverse),
                                 to_cosine_frame(disc.half_y, t1, t2, normal, inverse));
    }

    float integrate_ltc_tube(const math::vec3& position,
                             const math::vec3& normal,
                             const math::vec3& view,
                             const math::vec4& inverse,
                             const ltc_tube& tube)
    {
        // The cylinder as the rectangle along its axis, as wide as the tube,
        // at right angles to the plane through the point and the axis: every
        // ray from the point to the axis meets it square across its width
        // and foreshortened along its length as the cylinder's outline is,
        // so it subtends what the cylinder does.
        const math::vec3 axis = math::normalize(tube.half_axis);
        const math::vec3 to_center = tube.center - position;
        const math::vec3 foot = to_center - axis * math::dot(to_center, axis);
        math::vec3 across = math::cross(axis, foot);
        float integral = 0.0f;
        if (math::dot(across, across) > 1e-12f)
        {
            across = math::normalize(across) * tube.radius;
            const std::array<math::vec3, 4> ribbon{tube.center - tube.half_axis - across,
                                                   tube.center + tube.half_axis - across,
                                                   tube.center + tube.half_axis + across,
                                                   tube.center - tube.half_axis + across};
            integral += std::abs(integrate_ltc_polygon(position, normal, view, inverse, ribbon));
        }
        math::vec3 t1;
        math::vec3 t2;
        tangent_frame(normal, view, t1, t2);
        // Each cap: half a disc of the tube's radius facing the point.
        for (const float end : {-1.0f, 1.0f})
        {
            const math::vec3 cap = tube.center + tube.half_axis * end;
            const math::vec3 toward = cap - position;
            const float toward_length = math::length(toward);
            if (toward_length <= tube.radius)
            {
                continue;
            }
            const math::vec3 facing = toward / toward_length;
            math::vec3 side = math::cross(facing, axis);
            if (math::dot(side, side) < 1e-8f)
            {
                side = std::abs(facing.z) < 0.999f ? math::cross(facing, math::vec3{0.0f, 0.0f, 1.0f})
                                                   : math::cross(facing, math::vec3{1.0f, 0.0f, 0.0f});
            }
            side = math::normalize(side) * tube.radius;
            const math::vec3 up = math::cross(facing, side);
            integral += 0.5f * integrate_ellipse(to_cosine_frame(toward, t1, t2, normal, inverse),
                                                 to_cosine_frame(side, t1, t2, normal, inverse),
                                                 to_cosine_frame(up, t1, t2, normal, inverse));
        }
        return integral;
    }

    ltc_shading shade_disc_light(const math::vec3& position,
                                 const math::vec3& normal,
                                 const math::vec3& view,
                                 float roughness,
                                 const ltc_disc& disc)
    {
        return shade_with(normal,
                          view,
                          roughness,
                          [&](const math::vec4& inverse)
                          { return integrate_ltc_disc(position, normal, view, inverse, disc); });
    }

    ltc_shading shade_tube_light(const math::vec3& position,
                                 const math::vec3& normal,
                                 const math::vec3& view,
                                 float roughness,
                                 const ltc_tube& tube)
    {
        return shade_with(normal,
                          view,
                          roughness,
                          [&](const math::vec4& inverse)
                          { return integrate_ltc_tube(position, normal, view, inverse, tube); });
    }

    ltc_shading integrate_disc_light(const math::vec3& position,
                                     const math::vec3& normal,
                                     const math::vec3& view,
                                     float roughness,
                                     const ltc_disc& disc,
                                     uint32_t steps)
    {
        const math::vec3 facing = math::cross(disc.half_x, disc.half_y);
        const float square_area = 4.0f * math::length(facing);
        const math::vec3 light_normal = math::normalize(facing);
        const float n_dot_v = std::max(math::dot(normal, view), 1e-4f);
        const float cell_area = square_area / static_cast<float>(steps * steps);
        direct_sum sum;
        for (uint32_t j = 0; j < steps; ++j)
        {
            for (uint32_t i = 0; i < steps; ++i)
            {
                const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(steps) * 2.0f - 1.0f;
                const float v = (static_cast<float>(j) + 0.5f) / static_cast<float>(steps) * 2.0f - 1.0f;
                if (u * u + v * v > 1.0f)
                {
                    continue;
                }
                const math::vec3 point = disc.center + disc.half_x * u + disc.half_y * v;
                sum.add(position, normal, view, n_dot_v, roughness, point, light_normal, disc.two_sided, cell_area);
            }
        }
        return sum.result();
    }

    ltc_shading integrate_tube_light(const math::vec3& position,
                                     const math::vec3& normal,
                                     const math::vec3& view,
                                     float roughness,
                                     const ltc_tube& tube,
                                     uint32_t steps)
    {
        const float half_length = math::length(tube.half_axis);
        const math::vec3 axis = tube.half_axis / half_length;
        const math::vec3 helper = std::abs(axis.z) < 0.9f ? math::vec3{0.0f, 0.0f, 1.0f} : math::vec3{1.0f, 0.0f, 0.0f};
        const math::vec3 b1 = math::normalize(math::cross(axis, helper));
        const math::vec3 b2 = math::cross(axis, b1);
        const float n_dot_v = std::max(math::dot(normal, view), 1e-4f);
        // A thin tube's outline is its axis and its radius: few elements
        // around it and over its caps carry it, as many along it as asked.
        constexpr uint32_t around = 32;
        constexpr uint32_t cap_rings = 8;
        const float step_around = 2.0f * math::pi / static_cast<float>(around);
        direct_sum sum;
        // The cylinder.
        const float band = 2.0f * half_length / static_cast<float>(steps);
        for (uint32_t i = 0; i < steps; ++i)
        {
            const float s = (static_cast<float>(i) + 0.5f) / static_cast<float>(steps) * 2.0f - 1.0f;
            for (uint32_t j = 0; j < around; ++j)
            {
                const float phi = (static_cast<float>(j) + 0.5f) * step_around;
                const math::vec3 out = b1 * std::cos(phi) + b2 * std::sin(phi);
                const math::vec3 point = tube.center + tube.half_axis * s + out * tube.radius;
                sum.add(
                    position, normal, view, n_dot_v, roughness, point, out, false, band * tube.radius * step_around);
            }
        }
        // The caps, hemispheres about the axis.
        const float step_polar = 0.5f * math::pi / static_cast<float>(cap_rings);
        for (const float end : {-1.0f, 1.0f})
        {
            for (uint32_t i = 0; i < cap_rings; ++i)
            {
                const float theta = (static_cast<float>(i) + 0.5f) * step_polar;
                const float element = tube.radius * tube.radius * std::sin(theta) * step_polar * step_around;
                for (uint32_t j = 0; j < around; ++j)
                {
                    const float phi = (static_cast<float>(j) + 0.5f) * step_around;
                    const math::vec3 out =
                        axis * (end * std::cos(theta)) + (b1 * std::cos(phi) + b2 * std::sin(phi)) * std::sin(theta);
                    const math::vec3 point = tube.center + tube.half_axis * end + out * tube.radius;
                    sum.add(position, normal, view, n_dot_v, roughness, point, out, false, element);
                }
            }
        }
        return sum.result();
    }
} // namespace rendering_engine
