// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/passes/post/fsr2_constants.hpp>
#include <rendering_engine/passes/post/fsr2_pass.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;
    namespace gpu = rendering_engine::gpu;

    constexpr uint32_t spirv_magic = 0x07230203u;
    // "DXBC", the first word of a DXIL container.
    constexpr uint32_t dxil_magic = 0x43425844u;

    // The kernels, each FidelityFX's pass of the same name.
    constexpr std::array<const char*, 5> fsr2_kernels{
        "passes/fsr2_luminance_pyramid.hlsl",
        "passes/fsr2_reconstruct_previous_depth.hlsl",
        "passes/fsr2_depth_clip.hlsl",
        "passes/fsr2_lock.hlsl",
        "passes/fsr2_accumulate.hlsl",
    };

    // The member offsets each struct of a SPIR-V module is decorated with,
    // by the struct's id, in member order.
    std::map<uint32_t, std::vector<uint32_t>> struct_member_offsets(const std::vector<uint32_t>& spirv)
    {
        constexpr uint32_t op_member_decorate = 72;
        constexpr uint32_t decoration_offset = 35;
        std::map<uint32_t, std::vector<uint32_t>> offsets;
        std::size_t word = 5;
        while (word < spirv.size())
        {
            const uint32_t count = spirv[word] >> 16u;
            if (count == 0)
            {
                break;
            }
            if ((spirv[word] & 0xFFFFu) == op_member_decorate && count >= 5 && spirv[word + 3] == decoration_offset)
            {
                std::vector<uint32_t>& members = offsets[spirv[word + 1]];
                const uint32_t member = spirv[word + 2];
                if (members.size() <= member)
                {
                    members.resize(member + 1);
                }
                members[member] = spirv[word + 4];
            }
            word += count;
        }
        return offsets;
    }

    // FidelityFX Super Resolution 2.2's halton() (ffx_fsr2.cpp), the
    // reference the engine's jitter is held to.
    float reference_halton(int32_t index, int32_t base)
    {
        float f = 1.0f;
        float result = 0.0f;
        for (int32_t current_index = index; current_index > 0;)
        {
            f /= static_cast<float>(base);
            result = result + f * static_cast<float>(current_index % base);
            current_index =
                static_cast<int32_t>(std::floor(static_cast<float>(current_index) / static_cast<float>(base)));
        }
        return result;
    }

    // ffxFsr2GetJitterOffset.
    math::vec2 reference_jitter_offset(int32_t index, int32_t phase_count)
    {
        return math::vec2{reference_halton((index % phase_count) + 1, 2) - 0.5f,
                          reference_halton((index % phase_count) + 1, 3) - 0.5f};
    }

    // setupDeviceDepthToViewSpaceDepthParams for a finite inverted
    // projection, from its planes and its vertical field of view.
    std::array<float, 4> reference_depth_factors(float near_plane, float far_plane, float fov_y, float aspect)
    {
        const float q = near_plane / (far_plane - near_plane);
        const float cot_half_fov_y = std::cos(0.5f * fov_y) / std::sin(0.5f * fov_y);
        const float a = cot_half_fov_y / aspect;
        const float b = cot_half_fov_y;
        return {-q, q * far_plane, 1.0f / a, 1.0f / b};
    }

    float view_depth(const std::array<float, 4>& factors, float device_depth)
    {
        return factors[1] / (device_depth - factors[0]);
    }

    re::fsr2_frame_inputs frame_inputs(
        uint32_t render_width, uint32_t render_height, uint32_t output_width, uint32_t output_height, bool reset)
    {
        re::fsr2_frame_inputs inputs{};
        inputs.render_width = render_width;
        inputs.render_height = render_height;
        inputs.output_width = output_width;
        inputs.output_height = output_height;
        inputs.projection =
            math::perspective_reversed(1.0f, static_cast<float>(render_width) / render_height, 0.1f, 500.0f);
        inputs.delta_seconds = 1.0f / 60.0f;
        inputs.reset = reset;
        return inputs;
    }
} // namespace

TEST_CASE("fsr2 constants: the jitter is ffxFsr2GetJitterOffset's Halton (2, 3) sequence")
{
    for (const uint32_t phase_count : {1u, 8u, 18u, 32u, 72u, 128u})
    {
        for (int32_t index = 0; index < 300; ++index)
        {
            const math::vec2 expected = reference_jitter_offset(index, static_cast<int32_t>(phase_count));
            const math::vec2 offset = re::fsr2_jitter_offset(static_cast<uint64_t>(index), phase_count);
            CAPTURE(phase_count);
            CAPTURE(index);
            CHECK(offset.x == expected.x);
            CHECK(offset.y == expected.y);
            CHECK(offset.x >= -0.5f);
            CHECK(offset.x < 0.5f);
            CHECK(offset.y >= -0.5f);
            CHECK(offset.y < 0.5f);
        }
    }

    // The first points: Halton (2, 3) from index 1, centred.
    const math::vec2 first = re::fsr2_jitter_offset(0, 8);
    CHECK(first.x == doctest::Approx(0.0f));
    CHECK(first.y == doctest::Approx(1.0f / 3.0f - 0.5f));
    const math::vec2 second = re::fsr2_jitter_offset(1, 8);
    CHECK(second.x == doctest::Approx(-0.25f));
    CHECK(second.y == doctest::Approx(2.0f / 3.0f - 0.5f));

    // The sequence repeats every phase_count frames, and a count of 0 is 1.
    CHECK(re::fsr2_jitter_offset(8, 8).x == first.x);
    CHECK(re::fsr2_jitter_offset(8, 8).y == first.y);
    CHECK(re::fsr2_jitter_offset(5, 0).x == re::fsr2_jitter_offset(0, 1).x);
    CHECK(re::fsr2_jitter_offset(5, 0).y == re::fsr2_jitter_offset(0, 1).y);
    // Indices past 32 bits wrap the same way.
    CHECK(re::fsr2_jitter_offset((uint64_t{1} << 40) + 3, 32).x == re::fsr2_jitter_offset(3, 32).x);
}

TEST_CASE("fsr2 constants: the NDC jitter is FSR 2's pixel jitter over the render size, y up")
{
    constexpr uint32_t render_width = 960;
    constexpr uint32_t render_height = 540;
    constexpr uint32_t output_width = 1920;
    const uint32_t phases = re::upscaler_jitter_phase_count(render_width, output_width);
    REQUIRE(phases == 32);

    for (uint64_t frame = 0; frame < 70; ++frame)
    {
        const math::vec2 offset = re::fsr2_jitter_offset(frame, phases);
        const math::vec2 ndc = re::fsr2_jitter_ndc(frame, render_width, render_height, output_width);
        CAPTURE(frame);
        // FSR 2's integration: 2 * x / width, -2 * y / height.
        CHECK(ndc.x == doctest::Approx(2.0f * offset.x / render_width));
        CHECK(ndc.y == doctest::Approx(-2.0f * offset.y / render_height));

        // The kernels are handed the pixel jitter back.
        const math::vec2 pixels = re::fsr2_jitter_pixels(ndc, render_width, render_height);
        CHECK(pixels.x == doctest::Approx(offset.x));
        CHECK(pixels.y == doctest::Approx(offset.y));
    }

    // Native resolution cycles FSR 2's base of 8 phases.
    CHECK(re::fsr2_jitter_ndc(8, 1920, 1080, 1920).x == re::fsr2_jitter_ndc(0, 1920, 1080, 1920).x);

    const math::vec2 none = re::fsr2_jitter_ndc(3, 0, 540, 1920);
    CHECK(none.x == 0.0f);
    CHECK(none.y == 0.0f);
}

TEST_CASE("fsr2 constants: a perspective projection gives FSR 2's depth factors for its planes and field of view")
{
    constexpr float near_plane = 0.1f;
    constexpr float far_plane = 500.0f;
    constexpr float fov_y = 1.0f;
    constexpr float aspect = 16.0f / 9.0f;
    const re::fsr2_view_factors factors =
        re::fsr2_projection_factors(math::perspective_reversed(fov_y, aspect, near_plane, far_plane));
    const std::array<float, 4> expected = reference_depth_factors(near_plane, far_plane, fov_y, aspect);
    for (std::size_t i = 0; i < 4; ++i)
    {
        CAPTURE(i);
        CHECK(factors.device_to_view_depth[i] == doctest::Approx(expected[i]).epsilon(1e-5));
    }

    // FSR 2's horizontal half field of view from the vertical one.
    const float horizontal = std::atan(std::tan(fov_y / 2.0f) * aspect) * 2.0f;
    CHECK(factors.tan_half_fov == doctest::Approx(std::tan(horizontal * 0.5f)).epsilon(1e-5));

    // Device depth turns back into the distance in front of the camera.
    CHECK(view_depth(factors.device_to_view_depth, 1.0f) == doctest::Approx(near_plane).epsilon(1e-4));
    CHECK(view_depth(factors.device_to_view_depth, 0.0f) == doctest::Approx(far_plane).epsilon(1e-3));
    const math::mat4 projection = math::perspective_reversed(fov_y, aspect, near_plane, far_plane);
    const math::vec4 clip = projection * math::vec4{0.0f, 0.0f, -10.0f, 1.0f};
    CHECK(view_depth(factors.device_to_view_depth, clip.z / clip.w) == doctest::Approx(10.0f).epsilon(1e-3));
}

TEST_CASE("fsr2 constants: a far plane at infinity gives FSR 2's factors for an infinite inverted depth")
{
    constexpr float near_plane = 0.5f;
    const re::fsr2_view_factors factors =
        re::fsr2_projection_factors(math::perspective_reversed_infinite(1.0f, 16.0f / 9.0f, near_plane));
    CHECK(factors.device_to_view_depth[0] == -std::numeric_limits<float>::epsilon());
    CHECK(factors.device_to_view_depth[1] == doctest::Approx(near_plane));
    CHECK(view_depth(factors.device_to_view_depth, 1.0f) == doctest::Approx(near_plane));
    CHECK(view_depth(factors.device_to_view_depth, near_plane / 1000.0f) == doctest::Approx(1000.0f).epsilon(1e-3));
    CHECK(std::isfinite(view_depth(factors.device_to_view_depth, 0.0f)));
}

TEST_CASE("fsr2 constants: an orthographic projection orders depth as it does, out to its far plane")
{
    for (const float near_plane : {1.0f, 0.0f, -20.0f})
    {
        CAPTURE(near_plane);
        const re::fsr2_view_factors factors =
            re::fsr2_projection_factors(math::ortho_reversed(-10.0f, 10.0f, -5.0f, 5.0f, near_plane, 100.0f));
        // FSR 2's factors for planes at half the far plane and the far plane.
        const float q = 50.0f / (100.0f - 50.0f);
        CHECK(factors.device_to_view_depth[0] == doctest::Approx(-q));
        CHECK(factors.device_to_view_depth[1] == doctest::Approx(q * 100.0f));
        CHECK(factors.device_to_view_depth[2] == 0.0f);
        CHECK(factors.device_to_view_depth[3] == 0.0f);
        CHECK(factors.tan_half_fov == 0.0f);
        CHECK(view_depth(factors.device_to_view_depth, 1.0f) == doctest::Approx(50.0f));
        CHECK(view_depth(factors.device_to_view_depth, 0.0f) == doctest::Approx(100.0f));
        float previous = 0.0f;
        for (int step = 0; step <= 16; ++step)
        {
            const float distance = view_depth(factors.device_to_view_depth, 1.0f - static_cast<float>(step) / 16.0f);
            CHECK(distance > previous);
            previous = distance;
        }
    }
}

TEST_CASE("fsr2 constants: a projection with no depth range gets a default camera's planes")
{
    const re::fsr2_view_factors factors = re::fsr2_projection_factors(math::mat4{});
    CHECK(view_depth(factors.device_to_view_depth, 1.0f) == doctest::Approx(0.1f));
    CHECK(view_depth(factors.device_to_view_depth, 0.0f) == doctest::Approx(1000.0f).epsilon(1e-4));
    CHECK(factors.tan_half_fov == 0.0f);
}

TEST_CASE("fsr2 constants: a frame's sizes, scales and luminance mip are ffxFsr2ContextDispatch's")
{
    re::fsr2_history history{};
    re::fsr2_frame_inputs inputs = frame_inputs(960, 540, 1920, 1080, true);
    inputs.jitter_ndc = re::fsr2_jitter_ndc(5, 960, 540, 1920);
    const re::fsr2_constants constants = re::fsr2_frame_constants(inputs, history);

    CHECK(constants.render_size == std::array<int32_t, 2>{960, 540});
    CHECK(constants.max_render_size == std::array<int32_t, 2>{960, 540});
    CHECK(constants.input_color_resource_dimensions == std::array<int32_t, 2>{960, 540});
    CHECK(constants.display_size == std::array<int32_t, 2>{1920, 1080});
    // Level 4 of a chain based at half the render size: a 32nd, rounded down.
    CHECK(constants.luma_mip_level_to_use == 4);
    CHECK(constants.luma_mip_dimensions == std::array<int32_t, 2>{30, 16});
    CHECK(constants.downscale_factor[0] == doctest::Approx(0.5f));
    CHECK(constants.downscale_factor[1] == doctest::Approx(0.5f));
    CHECK(constants.motion_vector_scale == std::array<float, 2>{-1.0f, -1.0f});
    CHECK(constants.motion_vector_jitter_cancellation == std::array<float, 2>{0.0f, 0.0f});
    CHECK(constants.pre_exposure == 1.0f);
    CHECK(constants.previous_frame_pre_exposure == 1.0f);
    CHECK(constants.view_space_to_meters_factor == 1.0f);
    CHECK(constants.dynamic_res_change_factor == 0.0f);
    CHECK(constants.delta_time == doctest::Approx(1.0f / 60.0f));
    CHECK(constants.engine_exposure == 0u);

    const math::vec2 offset = re::fsr2_jitter_offset(5, 32);
    CHECK(constants.jitter[0] == doctest::Approx(offset.x));
    CHECK(constants.jitter[1] == doctest::Approx(offset.y));

    const re::fsr2_view_factors factors = re::fsr2_projection_factors(inputs.projection);
    CHECK(constants.device_to_view_depth == factors.device_to_view_depth);
    CHECK(constants.tan_half_fov == factors.tan_half_fov);

    // The frame time is clamped to [0, 1] seconds.
    inputs.delta_seconds = 2.5f;
    CHECK(re::fsr2_frame_constants(inputs, history).delta_time == 1.0f);
    inputs.delta_seconds = -1.0f;
    CHECK(re::fsr2_frame_constants(inputs, history).delta_time == 0.0f);

    inputs.engine_exposure = true;
    CHECK(re::fsr2_frame_constants(inputs, history).engine_exposure == 1u);

    // Rendering at the output size scales nothing.
    const re::fsr2_constants native = re::fsr2_frame_constants(frame_inputs(1920, 1080, 1920, 1080, true), history);
    CHECK(native.downscale_factor == std::array<float, 2>{1.0f, 1.0f});
    CHECK(native.luma_mip_dimensions == std::array<int32_t, 2>{60, 33});
}

TEST_CASE("fsr2 constants: the frame index restarts on a reset and counts up otherwise")
{
    re::fsr2_history history{};
    CHECK(re::fsr2_frame_constants(frame_inputs(960, 540, 1920, 1080, true), history).frame_index == 0);
    CHECK(re::fsr2_frame_constants(frame_inputs(960, 540, 1920, 1080, false), history).frame_index == 1);
    CHECK(re::fsr2_frame_constants(frame_inputs(960, 540, 1920, 1080, false), history).frame_index == 2);
    CHECK(history.frame_index == 2);
    CHECK(re::fsr2_frame_constants(frame_inputs(960, 540, 1920, 1080, true), history).frame_index == 0);
    CHECK(re::fsr2_frame_constants(frame_inputs(960, 540, 1920, 1080, false), history).frame_index == 1);
}

TEST_CASE("fsr2 constants: the locks' jitter phase count follows the sequence's length a frame at a time")
{
    re::fsr2_history history{};
    // A reset takes the sequence's length at once: 8 * 2 * 2 at half resolution.
    CHECK(re::fsr2_frame_constants(frame_inputs(960, 540, 1920, 1080, true), history).jitter_sequence_length == 32.0f);

    // At two thirds of the output, the sequence is 8 * 1.5 * 1.5 = 18 long:
    // the count steps down to it one a frame, then stays.
    REQUIRE(re::upscaler_jitter_phase_count(1280, 1920) == 18);
    for (int step = 1; step <= 14; ++step)
    {
        CAPTURE(step);
        CHECK(re::fsr2_frame_constants(frame_inputs(1280, 720, 1920, 1080, false), history).jitter_sequence_length ==
              static_cast<float>(32 - step));
    }
    CHECK(re::fsr2_frame_constants(frame_inputs(1280, 720, 1920, 1080, false), history).jitter_sequence_length ==
          18.0f);

    // And up again.
    CHECK(re::fsr2_frame_constants(frame_inputs(960, 540, 1920, 1080, false), history).jitter_sequence_length == 19.0f);
    CHECK(history.jitter_phase_count == 19.0f);

    // A reset jumps; so does the first frame of a history with no count.
    CHECK(re::fsr2_frame_constants(frame_inputs(960, 540, 1920, 1080, true), history).jitter_sequence_length == 32.0f);
    re::fsr2_history fresh{};
    CHECK(re::fsr2_frame_constants(frame_inputs(1920, 1080, 1920, 1080, false), fresh).jitter_sequence_length == 8.0f);
}

TEST_CASE("fsr2 constants: the luminance pyramid dispatches SpdSetup's work groups and levels")
{
    const re::fsr2_spd_dispatch hd = re::fsr2_spd_setup(1280, 720);
    CHECK(hd.groups_x == 20);
    CHECK(hd.groups_y == 12);
    CHECK(hd.constants.num_work_groups == 240);
    CHECK(hd.constants.mips == 10);
    CHECK(hd.constants.work_group_offset == std::array<uint32_t, 2>{0, 0});
    CHECK(hd.constants.render_size == std::array<uint32_t, 2>{1280, 720});

    const re::fsr2_spd_dispatch full_hd = re::fsr2_spd_setup(1920, 1080);
    CHECK(full_hd.groups_x == 30);
    CHECK(full_hd.groups_y == 17);
    CHECK(full_hd.constants.num_work_groups == 510);
    CHECK(full_hd.constants.mips == 10);

    // A texel past a multiple of 64 takes another group.
    const re::fsr2_spd_dispatch odd = re::fsr2_spd_setup(65, 64);
    CHECK(odd.groups_x == 2);
    CHECK(odd.groups_y == 1);
    CHECK(odd.constants.mips == 6);

    // At most 12 levels.
    CHECK(re::fsr2_spd_setup(4096, 4096).constants.mips == 12);
    CHECK(re::fsr2_spd_setup(8192, 2048).constants.mips == 12);
    CHECK(re::fsr2_spd_setup(4096, 4096).constants.num_work_groups == 4096);

    const re::fsr2_spd_dispatch empty = re::fsr2_spd_setup(0, 720);
    CHECK(empty.groups_x == 0);
    CHECK(empty.groups_y == 0);
    CHECK(empty.constants.num_work_groups == 0);
}

TEST_CASE("fsr2 constants: FSR 2 runs on a render size whose luminance chain has every level it reads")
{
    CHECK(re::fsr2_render_size_supported(1920, 1080));
    CHECK(re::fsr2_render_size_supported(64, 32));
    CHECK(re::fsr2_render_size_supported(32, 64));
    CHECK_FALSE(re::fsr2_render_size_supported(32, 32));
    CHECK_FALSE(re::fsr2_render_size_supported(63, 63));
    CHECK_FALSE(re::fsr2_render_size_supported(1000, 31));
    CHECK_FALSE(re::fsr2_render_size_supported(0, 0));
}

TEST_CASE("fsr2 pass: a view at a render size FSR 2 does not run at renders without jitter")
{
    for (uint64_t frame = 0; frame < 40; ++frame)
    {
        CAPTURE(frame);
        // An 80x45 view at the quality preset renders 54x30, short of 32 on a
        // side; a 72x60 one at 0.67 renders 48x40, short of 64 along its
        // longer side.
        const math::vec2 short_side = re::fsr2_view_jitter(frame, 54, 30, 80);
        CHECK(short_side.x == 0.0f);
        CHECK(short_side.y == 0.0f);
        const math::vec2 short_long_side = re::fsr2_view_jitter(frame, 48, 40, 72);
        CHECK(short_long_side.x == 0.0f);
        CHECK(short_long_side.y == 0.0f);

        // A size FSR 2 runs at renders with its sequence.
        const math::vec2 upscaled = re::fsr2_view_jitter(frame, 1280, 720, 1920);
        const math::vec2 expected = re::fsr2_jitter_ndc(frame, 1280, 720, 1920);
        CHECK(upscaled.x == expected.x);
        CHECK(upscaled.y == expected.y);
    }

    // The smallest size FSR 2 runs at is jittered: Halton (2, 3)'s second
    // point, (-0.25, 1/6) pixels.
    const math::vec2 smallest = re::fsr2_view_jitter(1, 64, 32, 96);
    CHECK(smallest.x == doctest::Approx(2.0f * -0.25f / 64.0f));
    CHECK(smallest.y == doctest::Approx(-2.0f * (2.0f / 3.0f - 0.5f) / 32.0f));
}

TEST_CASE("fsr2 kernels: every kernel and the output copy compile for Vulkan and Direct3D 12" *
          doctest::skip(!gpu::has_shader_compiler))
{
    for (const char* kernel : fsr2_kernels)
    {
        INFO(kernel);
        const std::vector<uint32_t> spirv =
            gpu::compile_library_shader(kernel, gpu::shader_stage::compute, {}, gpu::shader_target::spirv);
        REQUIRE_FALSE(spirv.empty());
        CHECK(spirv.front() == spirv_magic);
        const std::vector<uint32_t> dxil =
            gpu::compile_library_shader(kernel, gpu::shader_stage::compute, {}, gpu::shader_target::dxil);
        REQUIRE_FALSE(dxil.empty());
        CHECK(dxil.front() == dxil_magic);
    }
    // The fullscreen copy of the upscaled image into the pass's output.
    const std::vector<uint32_t> spirv = gpu::compile_library_shader(
        "passes/fsr2_output.hlsl", gpu::shader_stage::fragment, {}, gpu::shader_target::spirv);
    REQUIRE_FALSE(spirv.empty());
    CHECK(spirv.front() == spirv_magic);
    const std::vector<uint32_t> dxil = gpu::compile_library_shader(
        "passes/fsr2_output.hlsl", gpu::shader_stage::fragment, {}, gpu::shader_target::dxil);
    REQUIRE_FALSE(dxil.empty());
    CHECK(dxil.front() == dxil_magic);
}

TEST_CASE("fsr2 kernels: the constant blocks are laid out as the C++ side writes them" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // fsr2_constants as the kernels declare it: one struct of 20 members.
    const std::vector<uint32_t> expected{
        static_cast<uint32_t>(offsetof(re::fsr2_constants, render_size)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, max_render_size)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, display_size)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, input_color_resource_dimensions)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, luma_mip_dimensions)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, luma_mip_level_to_use)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, frame_index)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, device_to_view_depth)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, jitter)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, motion_vector_scale)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, downscale_factor)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, motion_vector_jitter_cancellation)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, pre_exposure)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, previous_frame_pre_exposure)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, tan_half_fov)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, jitter_sequence_length)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, delta_time)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, dynamic_res_change_factor)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, view_space_to_meters_factor)),
        static_cast<uint32_t>(offsetof(re::fsr2_constants, engine_exposure)),
    };
    const std::vector<uint32_t> spd_expected{
        static_cast<uint32_t>(offsetof(re::fsr2_spd_constants, mips)),
        static_cast<uint32_t>(offsetof(re::fsr2_spd_constants, num_work_groups)),
        static_cast<uint32_t>(offsetof(re::fsr2_spd_constants, work_group_offset)),
        static_cast<uint32_t>(offsetof(re::fsr2_spd_constants, render_size)),
    };

    for (const char* kernel : fsr2_kernels)
    {
        INFO(kernel);
        const std::map<uint32_t, std::vector<uint32_t>> offsets = struct_member_offsets(
            gpu::compile_library_shader(kernel, gpu::shader_stage::compute, {}, gpu::shader_target::spirv));
        bool constants = false;
        bool spd_constants = false;
        for (const auto& [id, members] : offsets)
        {
            constants = constants || members == expected;
            spd_constants = spd_constants || members == spd_expected;
        }
        CHECK(constants);
        CHECK(spd_constants == (kernel == fsr2_kernels[0]));
    }
}
