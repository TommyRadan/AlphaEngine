// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>

#include <core/math/constants.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/coordinate_convention.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace math = core::math;

    // The window position a viewport maps @p ndc to, the way the
    // rasteriser applies it.
    math::vec2 to_window(const gpu::viewport_transform& vp, const math::vec2& ndc)
    {
        return math::vec2{vp.x + (ndc.x + 1.0f) * 0.5f * vp.width, vp.y + (ndc.y + 1.0f) * 0.5f * vp.height};
    }

    // Twice the signed area of a triangle, positive when it winds
    // counter-clockwise in a y-up plane.
    float signed_area(const math::vec2& a, const math::vec2& b, const math::vec2& c)
    {
        return (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    }

    math::vec2 project(const math::mat4& view_projection, const math::vec3& point)
    {
        const math::vec4 clip = view_projection * math::vec4{point.x, point.y, point.z, 1.0f};
        return math::vec2{clip.x / clip.w, clip.y / clip.w};
    }

    // One face of a cube map: the axis it looks along, the up a face
    // rendered through look_at takes, and the cube lookup's rule for the
    // face (Vulkan's cube-map face selection table, which Direct3D and
    // Metal share): the direction's components that become s and t.
    struct cube_face_rule
    {
        math::vec3 dir;
        math::vec3 up;
        math::vec3 s_axis; // s_c = dot(direction, s_axis)
        math::vec3 t_axis; // t_c = dot(direction, t_axis)
    };

    constexpr std::array<cube_face_rule, 6> cube_faces = {{
        {{1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, -1.0f, 0.0f}},
        {{-1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, -1.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
        {{0.0f, 0.0f, 1.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}},
        {{0.0f, 0.0f, -1.0f}, {0.0f, -1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}},
    }};

    float dot3(const math::vec3& a, const math::vec3& b)
    {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }
} // namespace

TEST_CASE("coordinate convention: NDC is y-up and the texture origin is the top-left corner")
{
    // The picture's top-left corner.
    const math::vec2 top_left = gpu::ndc_to_texture(math::vec2{-1.0f, 1.0f});
    CHECK(top_left.x == doctest::Approx(0.0f));
    CHECK(top_left.y == doctest::Approx(0.0f));
    // Its bottom-right corner.
    const math::vec2 bottom_right = gpu::ndc_to_texture(math::vec2{1.0f, -1.0f});
    CHECK(bottom_right.x == doctest::Approx(1.0f));
    CHECK(bottom_right.y == doctest::Approx(1.0f));
    // And the centre.
    const math::vec2 centre = gpu::ndc_to_texture(math::vec2{0.0f, 0.0f});
    CHECK(centre.x == doctest::Approx(0.5f));
    CHECK(centre.y == doctest::Approx(0.5f));
}

TEST_CASE("coordinate convention: texture_to_ndc inverts ndc_to_texture")
{
    for (const math::vec2 ndc :
         {math::vec2{-1.0f, -1.0f}, math::vec2{0.25f, -0.75f}, math::vec2{-0.5f, 0.125f}, math::vec2{1.0f, 1.0f}})
    {
        const math::vec2 back = gpu::texture_to_ndc(gpu::ndc_to_texture(ndc));
        CHECK(back.x == doctest::Approx(ndc.x));
        CHECK(back.y == doctest::Approx(ndc.y));
    }
}

TEST_CASE("coordinate convention: the y-up viewport puts NDC +y on the rectangle's top row")
{
    // A 640 x 360 target.
    const gpu::viewport_transform full = gpu::y_up_viewport(0, 0, 640, 360);
    CHECK(full.height < 0.0f);

    const math::vec2 top_left = to_window(full, math::vec2{-1.0f, 1.0f});
    CHECK(top_left.x == doctest::Approx(0.0f));
    CHECK(top_left.y == doctest::Approx(0.0f));
    const math::vec2 bottom_right = to_window(full, math::vec2{1.0f, -1.0f});
    CHECK(bottom_right.x == doctest::Approx(640.0f));
    CHECK(bottom_right.y == doctest::Approx(360.0f));

    // A sub-rectangle measured from the top-left corner covers exactly
    // that rectangle.
    const gpu::viewport_transform inset = gpu::y_up_viewport(100, 40, 200, 120);
    const math::vec2 inset_top_left = to_window(inset, math::vec2{-1.0f, 1.0f});
    CHECK(inset_top_left.x == doctest::Approx(100.0f));
    CHECK(inset_top_left.y == doctest::Approx(40.0f));
    const math::vec2 inset_bottom_right = to_window(inset, math::vec2{1.0f, -1.0f});
    CHECK(inset_bottom_right.x == doctest::Approx(300.0f));
    CHECK(inset_bottom_right.y == doctest::Approx(160.0f));
}

TEST_CASE("coordinate convention: a pixel's window position and its texture coordinate agree")
{
    // What a pass writes at NDC p lands on the texel a later pass reads
    // at ndc_to_texture(p): window position / extent is the texture
    // coordinate of the same texel.
    const float width = 640.0f;
    const float height = 360.0f;
    const gpu::viewport_transform vp = gpu::y_up_viewport(0, 0, 640, 360);
    for (const math::vec2 ndc : {math::vec2{-0.9f, 0.8f}, math::vec2{0.3f, -0.6f}, math::vec2{0.0f, 0.99f}})
    {
        const math::vec2 window = to_window(vp, ndc);
        const math::vec2 uv = gpu::ndc_to_texture(ndc);
        CHECK(window.x / width == doctest::Approx(uv.x));
        CHECK(window.y / height == doctest::Approx(uv.y));
    }
}

TEST_CASE("coordinate convention: the scissor is the window rectangle, negative extents clamped")
{
    const gpu::window_rect rect = gpu::scissor_rect(10, 20, 30, 40);
    CHECK(rect.x == 10);
    CHECK(rect.y == 20);
    CHECK(rect.width == 30u);
    CHECK(rect.height == 40u);

    const gpu::window_rect empty = gpu::scissor_rect(5, 6, -3, -4);
    CHECK(empty.width == 0u);
    CHECK(empty.height == 0u);
}

TEST_CASE("coordinate convention: a cube face rendered through cube_face_projection matches the cube lookup")
{
    const math::mat4 projection = gpu::cube_face_projection(math::perspective(math::half_pi, 1.0f, 0.1f, 10.0f));
    const math::vec3 eye{0.0f, 0.0f, 0.0f};
    for (const cube_face_rule& face : cube_faces)
    {
        const math::mat4 view_projection = projection * math::look_at(eye, face.dir, face.up);
        // Off-axis directions inside the face's frustum, one per quadrant.
        for (const float a : {-0.6f, 0.4f})
        {
            for (const float b : {-0.3f, 0.7f})
            {
                const math::vec3 direction{face.dir.x + a * face.s_axis.x + b * face.t_axis.x,
                                           face.dir.y + a * face.s_axis.y + b * face.t_axis.y,
                                           face.dir.z + a * face.s_axis.z + b * face.t_axis.z};
                // Where the lookup reads it: s, t in [0, 1], t = 0 on the
                // face's first row.
                const float s = (dot3(direction, face.s_axis) + 1.0f) * 0.5f;
                const float t = (dot3(direction, face.t_axis) + 1.0f) * 0.5f;

                // Where the face pass writes it.
                const math::vec2 uv = gpu::ndc_to_texture(project(view_projection, direction));
                CHECK(uv.x == doctest::Approx(s));
                CHECK(uv.y == doctest::Approx(t));
            }
        }
    }
}

TEST_CASE("coordinate convention: cube_face_projection reverses the winding cube_face_winding names")
{
    const math::mat4 projection = gpu::cube_face_projection(math::perspective(math::half_pi, 1.0f, 0.1f, 10.0f));
    const math::mat4 view_projection =
        projection *
        math::look_at(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, -1.0f}, math::vec3{0.0f, 1.0f, 0.0f});
    // Counter-clockwise as the camera sees it (x right, y up at z = -2).
    const math::vec3 a{-0.5f, -0.5f, -2.0f};
    const math::vec3 b{0.5f, -0.5f, -2.0f};
    const math::vec3 c{0.0f, 0.5f, -2.0f};
    CHECK(signed_area(project(view_projection, a), project(view_projection, b), project(view_projection, c)) < 0.0f);
    CHECK(gpu::cube_face_winding(gpu::front_face::counter_clockwise) == gpu::front_face::clockwise);
    CHECK(gpu::cube_face_winding(gpu::front_face::clockwise) == gpu::front_face::counter_clockwise);
}
