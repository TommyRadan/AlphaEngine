// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Area lights, rectangles, discs and tubes, through linearly transformed
// cosines (LTC): Heitz, Dupuy, Hill and Neubelt, "Real-Time Polygonal-Light
// Shading with Linearly Transformed Cosines" (2016). The GGX lobe, per view angle and
// roughness, is fitted by a clamped cosine distribution transformed by a
// matrix, so its integral over a polygonal light is the clamped cosine's
// integral over the polygon transformed back: the sum over the polygon's
// edges, clipped to the upper hemisphere, of each edge's angle times the z
// of their normal, over 2 pi. The tables of those matrices are fitted to
// the BRDF of brdf.hlsli by scripts/fit_ltc.py. A disc and a tube follow
// Heitz and Hill, "Real-Time Line- and Disk-Light Shading with Linearly
// Transformed Cosines" (2017): the disc as an ellipse in the cosine's
// frame, integrated through the spherical cap of the same form factor, the
// tube as the rectangle of its axis and diameter facing the point, with
// half a disc at each end. This file is mirrored on
// the CPU, sample for sample, by rendering_engine/lighting/ltc.hpp, which
// the unit tests check against a direct integration of the BRDF.
#ifndef AE_AREA_LIGHTS_HLSLI
#define AE_AREA_LIGHTS_HLSLI

#include "include/constants.hlsli"

// The shape of an area light, in its packed cone w (packed_lights.hpp).
static const float AE_AREA_SHAPE_DISC = 1.0;
static const float AE_AREA_SHAPE_TUBE = 2.0;

// The integrals one area light gives a surface point, per unit of the
// light's radiance: the diffuse one (its form factor) and the specular one
// without Fresnel (x) and weighted by Schlick's (1 - V.H)^5 (y).
struct AreaLightIntegrals
{
    float diffuse;
    float2 specular;
};

// One edge's share of the clamped cosine's integral over a polygon, times
// 2 pi: the angle between two unit vectors over its sine, times the z of
// their cross product.
float ltc_integrate_edge(float3 a, float3 b)
{
    float cosine = clamp(dot(a, b), -1.0, 1.0);
    float angle = acos(cosine);
    float sine = sqrt(max(1.0 - cosine * cosine, 1e-7));
    return (a.x * b.y - a.y * b.x) * (angle / sine);
}

// A tangent frame about N with its first axis toward V; any tangent when V
// lies along N.
void ltc_tangent_frame(float3 N, float3 V, out float3 t1, out float3 t2)
{
    float3 along = V - N * dot(V, N);
    if (dot(along, along) < 1e-12)
    {
        along = abs(N.z) < 0.999 ? cross(N, float3(0.0, 0.0, 1.0)) : cross(N, float3(1.0, 0.0, 0.0));
    }
    t1 = normalize(along);
    t2 = cross(N, t1);
}

// The integral over the quad corners[0..3] of the clamped cosine
// transformed by the inverse transform (m00, m02, m20, m22) of
// [[m00, 0, m02], [0, 1, 0], [m20, 0, m22]], seen from position with normal N and
// view V, signed by the quad's winding.
float ltc_integrate_quad(float3 position, float3 N, float3 V, float4 inverse, float3 corners[4])
{
    float3 t1;
    float3 t2;
    ltc_tangent_frame(N, V, t1, t2);
    float3 local[4];
    [unroll] for (uint i = 0; i < 4; ++i)
    {
        float3 d = corners[i] - position;
        float x = dot(d, t1);
        float y = dot(d, t2);
        float z = dot(d, N);
        local[i] = float3(inverse.x * x + inverse.y * z, y, inverse.z * x + inverse.w * z);
    }
    // The quad clipped to the upper hemisphere: at most five vertices.
    float3 clipped[5];
    uint count = 0;
    [unroll] for (uint e = 0; e < 4; ++e)
    {
        float3 a = local[e];
        float3 b = local[(e + 1) % 4];
        if (a.z >= 0.0)
        {
            clipped[count++] = a;
        }
        if ((a.z >= 0.0) != (b.z >= 0.0))
        {
            clipped[count++] = a + (b - a) * (a.z / (a.z - b.z));
        }
    }
    if (count < 3)
    {
        return 0.0;
    }
    float sum = 0.0;
    for (uint k = 0; k < count; ++k)
    {
        sum += ltc_integrate_edge(normalize(clipped[k]), normalize(clipped[(k + 1) % count]));
    }
    return sum / (2.0 * PI);
}

// The integrals of the rectangle centred on center with half-extent axes
// halfX and halfY (emitting along cross(halfX, halfY), or from both faces
// when twoSided) at position, given the LTC cell sampled for the surface's
// roughness and N.V: its inverse transform and its magnitudes. Nothing
// reaches a point behind a one-sided rectangle.
AreaLightIntegrals rect_light_integrals(float3 position, float3 N, float3 V, float3 center, float3 halfX, float3 halfY,
                                        bool twoSided, float4 inverse, float2 magnitude)
{
    AreaLightIntegrals result;
    result.diffuse = 0.0;
    result.specular = float2(0.0, 0.0);
    if (!twoSided && dot(position - center, cross(halfX, halfY)) <= 0.0)
    {
        return result;
    }
    float3 corners[4];
    corners[0] = center - halfX - halfY;
    corners[1] = center + halfX - halfY;
    corners[2] = center + halfX + halfY;
    corners[3] = center - halfX + halfY;
    result.diffuse = abs(ltc_integrate_quad(position, N, V, float4(1.0, 0.0, 0.0, 1.0), corners));
    result.specular = abs(ltc_integrate_quad(position, N, V, inverse, corners)) * magnitude;
    return result;
}

// A direction d in the frame (t1, t2, N) transformed by the inverse
// transform (m00, m02, m20, m22).
float3 ltc_to_cosine_frame(float3 d, float3 t1, float3 t2, float3 N, float4 inverse)
{
    float x = dot(d, t1);
    float y = dot(d, t2);
    float z = dot(d, N);
    return float3(inverse.x * x + inverse.y * z, y, inverse.z * x + inverse.w * z);
}

// The roots of c0 + c1 x + c2 x^2 + c3 x^3 with three real roots, the
// middle one second (Blinn, "How to Solve a Cubic Equation, Part 5", 2007).
float3 ltc_solve_cubic(float c0, float c1, float c2, float c3)
{
    c0 /= c3;
    c1 /= c3;
    c2 /= c3;
    c1 /= 3.0;
    c2 /= 3.0;
    float a = 1.0;
    float b = c2;
    float c = c1;
    float d = c0;
    float3 delta = float3(-c2 * c2 + c1, -c1 * c2 + c0, c2 * c0 - c1 * c1);
    float discriminant = max(4.0 * delta.x * delta.z - delta.y * delta.y, 0.0);

    float dA = -2.0 * b * delta.x + delta.y;
    float theta = atan2(sqrt(discriminant), -dA) / 3.0;
    float x1a = 2.0 * sqrt(max(-delta.x, 0.0)) * cos(theta);
    float x3a = 2.0 * sqrt(max(-delta.x, 0.0)) * cos(theta + 2.0 / 3.0 * PI);
    float xl = (x1a + x3a) > 2.0 * b ? x1a : x3a;
    float2 xlc = float2(xl - b, a);

    float dD = -d * delta.y + 2.0 * c * delta.z;
    theta = atan2(d * sqrt(discriminant), -dD) / 3.0;
    float x1d = 2.0 * sqrt(max(-delta.z, 0.0)) * cos(theta);
    float x3d = 2.0 * sqrt(max(-delta.z, 0.0)) * cos(theta + 2.0 / 3.0 * PI);
    float xs = (x1d + x3d) < 2.0 * c ? x1d : x3d;
    float2 xsc = float2(-d, xs + c);

    float e = xlc.y * xsc.y;
    float f = -xlc.x * xsc.y - xlc.y * xsc.x;
    float g = xlc.x * xsc.x;
    float2 xmc = float2(c * f - b * g, -b * f + c * e);
    float3 root = float3(xsc.x / xsc.y, xmc.x / xmc.y, xlc.x / xlc.y);
    if (root.x < root.y && root.x < root.z)
    {
        root = root.yxz;
    }
    else if (root.z < root.x && root.z < root.y)
    {
        root = root.xzy;
    }
    return root;
}

// The clamped cosine's integral (over pi) over a spherical cap whose sine
// squared of its half-angle is sin2 and whose axis makes the cosine
// cosTheta with the normal, clipped to the horizon (Snyder, "Area Light
// Sources for Real-Time Graphics", 1996).
float ltc_clipped_sphere_integral(float cosTheta, float sin2)
{
    sin2 = clamp(sin2, 1e-7, 1.0 - 1e-7);
    cosTheta = clamp(cosTheta, -1.0, 1.0);
    if (cosTheta * cosTheta > sin2)
    {
        return max(sin2 * cosTheta, 0.0);
    }
    float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
    float x = sqrt(1.0 / sin2 - 1.0);
    float y = clamp(-x * cosTheta / max(sinTheta, 1e-7), -1.0, 1.0);
    float sinThetaY = sinTheta * sqrt(1.0 - y * y);
    float integral = (cosTheta * acos(y) - x * sinThetaY) * sin2 + atan(sinThetaY / x);
    return max(integral / PI, 0.0);
}

// The ellipse centred on center with axes v1 and v2, all in the cosine's
// frame: its clamped cosine integral through the spherical cap of the same
// form factor about the mean direction of the cone it subtends.
float ltc_integrate_ellipse(float3 center, float3 v1, float3 v2)
{
    float d11 = dot(v1, v1);
    float d22 = dot(v2, v2);
    float d12 = dot(v1, v2);
    float a;
    float b;
    if (abs(d12) / sqrt(d11 * d22) > 1e-4)
    {
        // The axes are not at right angles: the ellipse's principal axes
        // from the eigenvectors of its 2 x 2 form.
        float trace = d11 + d22;
        float det = sqrt(max(d11 * d22 - d12 * d12, 0.0));
        float u = 0.5 * sqrt(max(trace - 2.0 * det, 0.0));
        float v = 0.5 * sqrt(trace + 2.0 * det);
        float eMax = (u + v) * (u + v);
        float eMin = (u - v) * (u - v);
        float3 major;
        float3 minor;
        if (d11 > d22)
        {
            major = v1 * d12 + v2 * (eMax - d11);
            minor = v1 * d12 + v2 * (eMin - d11);
        }
        else
        {
            major = v2 * d12 + v1 * (eMax - d22);
            minor = v2 * d12 + v1 * (eMin - d22);
        }
        a = 1.0 / eMax;
        b = 1.0 / max(eMin, 1e-12);
        v1 = normalize(major);
        v2 = normalize(minor);
    }
    else
    {
        a = 1.0 / d11;
        b = 1.0 / d22;
        v1 *= sqrt(a);
        v2 *= sqrt(b);
    }
    float3 v3 = cross(v1, v2);
    if (dot(center, v3) < 0.0)
    {
        v3 = -v3;
    }
    float distance = dot(v3, center);
    if (distance < 1e-7)
    {
        return 0.0;
    }
    float x0 = dot(v1, center) / distance;
    float y0 = dot(v2, center) / distance;
    a *= distance * distance;
    b *= distance * distance;
    float c0 = a * b;
    float c1 = a * b * (1.0 + x0 * x0 + y0 * y0) - a - b;
    float c2 = 1.0 - a * (1.0 + x0 * x0) - b * (1.0 + y0 * y0);
    float3 roots = ltc_solve_cubic(c0, c1, c2, 1.0);
    float3 meanLocal = float3(a * x0 / (a - roots.y), b * y0 / (b - roots.y), 1.0);
    float3 mean = normalize(v1 * meanLocal.x + v2 * meanLocal.y + v3 * meanLocal.z);
    float l1 = sqrt(max(-roots.y / roots.z, 0.0));
    float l2 = sqrt(max(-roots.y / roots.x, 0.0));
    float formFactor = l1 * l2 / sqrt((1.0 + l1 * l1) * (1.0 + l2 * l2));
    return ltc_clipped_sphere_integral(mean.z, formFactor);
}

// The integral over the disc (an ellipse) centred on center with radius
// axes halfX and halfY, as ltc_integrate_quad gives a quad's, unsigned.
float ltc_integrate_disc(float3 position, float3 N, float3 V, float4 inverse, float3 center, float3 halfX, float3 halfY)
{
    float3 t1;
    float3 t2;
    ltc_tangent_frame(N, V, t1, t2);
    return ltc_integrate_ellipse(ltc_to_cosine_frame(center - position, t1, t2, N, inverse),
                                 ltc_to_cosine_frame(halfX, t1, t2, N, inverse),
                                 ltc_to_cosine_frame(halfY, t1, t2, N, inverse));
}

// The integral over the capsule along center +- halfAxis of the given
// radius: the cylinder as the rectangle of its axis and diameter at right
// angles to the plane through the point and the axis, which subtends what
// the cylinder does, and each cap as half a disc facing the point.
float ltc_integrate_tube(float3 position, float3 N, float3 V, float4 inverse, float3 center, float3 halfAxis, float radius)
{
    float3 axis = normalize(halfAxis);
    float3 toCenter = center - position;
    float3 foot = toCenter - axis * dot(toCenter, axis);
    float3 across = cross(axis, foot);
    float integral = 0.0;
    if (dot(across, across) > 1e-12)
    {
        across = normalize(across) * radius;
        float3 ribbon[4];
        ribbon[0] = center - halfAxis - across;
        ribbon[1] = center + halfAxis - across;
        ribbon[2] = center + halfAxis + across;
        ribbon[3] = center - halfAxis + across;
        integral += abs(ltc_integrate_quad(position, N, V, inverse, ribbon));
    }
    float3 t1;
    float3 t2;
    ltc_tangent_frame(N, V, t1, t2);
    [unroll] for (int end = -1; end <= 1; end += 2)
    {
        float3 toward = center + halfAxis * float(end) - position;
        float towardLength = length(toward);
        if (towardLength <= radius)
        {
            continue;
        }
        float3 facing = toward / towardLength;
        float3 side = cross(facing, axis);
        if (dot(side, side) < 1e-8)
        {
            side = abs(facing.z) < 0.999 ? cross(facing, float3(0.0, 0.0, 1.0)) : cross(facing, float3(1.0, 0.0, 0.0));
        }
        side = normalize(side) * radius;
        float3 up = cross(facing, side);
        integral += 0.5 * ltc_integrate_ellipse(ltc_to_cosine_frame(toward, t1, t2, N, inverse),
                                                ltc_to_cosine_frame(side, t1, t2, N, inverse),
                                                ltc_to_cosine_frame(up, t1, t2, N, inverse));
    }
    return integral;
}

// The integrals of an area light, as its packed entry holds it (lights.hlsli:
// its centre, its first axis and sidedness in direction, its second axis or
// a tube's radius in cone xyz and its shape in cone w), at position, given
// the LTC cell sampled for the surface's roughness and N.V.
AreaLightIntegrals area_light_integrals(float3 position, float3 N, float3 V, float3 center, float4 direction, float4 cone,
                                        float4 inverse, float2 magnitude)
{
    if (cone.w < AE_AREA_SHAPE_DISC - 0.5)
    {
        return rect_light_integrals(position, N, V, center, direction.xyz, cone.xyz, direction.w > 0.5, inverse,
                                    magnitude);
    }
    AreaLightIntegrals result;
    result.diffuse = 0.0;
    result.specular = float2(0.0, 0.0);
    float4 identity = float4(1.0, 0.0, 0.0, 1.0);
    if (cone.w < AE_AREA_SHAPE_TUBE - 0.5)
    {
        if (direction.w < 0.5 && dot(position - center, cross(direction.xyz, cone.xyz)) <= 0.0)
        {
            return result;
        }
        result.diffuse = ltc_integrate_disc(position, N, V, identity, center, direction.xyz, cone.xyz);
        result.specular = ltc_integrate_disc(position, N, V, inverse, center, direction.xyz, cone.xyz) * magnitude;
        return result;
    }
    result.diffuse = ltc_integrate_tube(position, N, V, identity, center, direction.xyz, cone.x);
    result.specular = ltc_integrate_tube(position, N, V, inverse, center, direction.xyz, cone.x) * magnitude;
    return result;
}

// A representative point of an area light for a specular lobe too cheap to
// integrate (the phong material's): the point of a rect or disc nearest
// the ray from position along the reflection R, clamped into its shape, or
// the point of a tube's axis nearest that ray (Karis, "Real Shading in
// Unreal Engine 4", 2013). Approximate: it finds the brightest point of a
// mirror-like lobe, not the integral of a rough one.
float3 area_light_representative_point(float3 position, float3 R, float3 center, float4 direction, float4 cone)
{
    if (cone.w > AE_AREA_SHAPE_TUBE - 0.5)
    {
        float3 p0 = center - direction.xyz - position;
        float3 p1 = center + direction.xyz - position;
        float3 segment = p1 - p0;
        float along = dot(R, segment);
        float t = (dot(R, p0) * along - dot(p0, segment)) / max(dot(segment, segment) - along * along, 1e-8);
        return position + p0 + segment * saturate(t);
    }
    float3 halfX = direction.xyz;
    float3 halfY = cone.xyz;
    float3 normal = cross(halfX, halfY);
    float facing = dot(R, normal);
    float3 onPlane = center;
    if (abs(facing) > 1e-6)
    {
        float t = dot(center - position, normal) / facing;
        onPlane = position + R * max(t, 0.0);
    }
    float3 offset = onPlane - center;
    float lengthX2 = max(dot(halfX, halfX), 1e-12);
    float lengthY2 = max(dot(halfY, halfY), 1e-12);
    float2 uv = float2(dot(offset, halfX) / lengthX2, dot(offset, halfY) / lengthY2);
    if (cone.w > AE_AREA_SHAPE_DISC - 0.5)
    {
        uv /= max(length(uv), 1.0);
    }
    else
    {
        uv = clamp(uv, -1.0, 1.0);
    }
    return center + halfX * uv.x + halfY * uv.y;
}

#endif // AE_AREA_LIGHTS_HLSLI
