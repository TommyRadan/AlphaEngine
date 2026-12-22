// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/passes/post/fsr3_frame_generator.hpp>
#include <rendering_engine/passes/post/fsr3_frame_interpolation_constants.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;
    namespace gpu = rendering_engine::gpu;

    constexpr uint32_t spirv_magic = 0x07230203u;
    // "DXBC", the first word of a DXIL container.
    constexpr uint32_t dxil_magic = 0x43425844u;

    // The kernels, each FidelityFX's pass of the same name, and the engine's
    // two of its own (the depth clear and the keeping of the image).
    constexpr std::array<const char*, 11> fsr3_kernels{
        "passes/fsr3_fi_clear_depth.hlsl",
        "passes/fsr3_fi_reconstruct_and_dilate.hlsl",
        "passes/fsr3_fi_setup.hlsl",
        "passes/fsr3_fi_reconstruct_previous_depth.hlsl",
        "passes/fsr3_fi_game_motion_vector_field.hlsl",
        "passes/fsr3_fi_game_vector_field_inpainting_pyramid.hlsl",
        "passes/fsr3_fi_disocclusion_mask.hlsl",
        "passes/fsr3_fi_interpolate.hlsl",
        "passes/fsr3_fi_inpainting_pyramid.hlsl",
        "passes/fsr3_fi_inpainting.hlsl",
        "passes/fsr3_fi_keep_source.hlsl",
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

    // FidelityFX's setupDeviceDepthToViewSpaceDepthParams
    // (ffx_frameinterpolation.cpp) for a finite inverted projection, from
    // its planes and its vertical field of view, with a
    // view-space-to-metres factor of 1.
    std::array<float, 4> reference_depth_factors(float near_plane, float far_plane, float fov_y, float aspect)
    {
        const float q = near_plane / (far_plane - near_plane);
        const float c = q;
        const float e = q * far_plane;
        const float cot_half_fov_y = std::cos(0.5f * fov_y) / std::sin(0.5f * fov_y);
        const float a = cot_half_fov_y / aspect;
        const float b = cot_half_fov_y;
        return {-1.0f * c, e * 1.0f, 1.0f / a, 1.0f / b};
    }

    // ffxSpdSetup (spd/ffx_spd.h) over the rectangle (0, 0, width, height),
    // with the levels it works out itself.
    re::fsr3_fi_pyramid_dispatch reference_spd_setup(uint32_t width, uint32_t height)
    {
        const std::array<uint32_t, 4> rect{0, 0, width, height};
        re::fsr3_fi_pyramid_dispatch dispatch{};
        dispatch.constants.work_group_offset = {rect[0] / 64, rect[1] / 64};
        const uint32_t end_x = (rect[0] + rect[2] - 1) / 64;
        const uint32_t end_y = (rect[1] + rect[3] - 1) / 64;
        dispatch.groups_x = end_x + 1 - dispatch.constants.work_group_offset[0];
        dispatch.groups_y = end_y + 1 - dispatch.constants.work_group_offset[1];
        dispatch.constants.num_work_groups = dispatch.groups_x * dispatch.groups_y;
        const uint32_t resolution = std::max(rect[2], rect[3]);
        dispatch.constants.mips =
            static_cast<uint32_t>(std::min(std::floor(std::log2(static_cast<float>(resolution))), 12.0f));
        return dispatch;
    }

    re::fsr3_fi_frame_inputs frame_inputs(
        uint32_t render_width, uint32_t render_height, uint32_t display_width, uint32_t display_height, bool reset)
    {
        re::fsr3_fi_frame_inputs inputs{};
        inputs.render_width = render_width;
        inputs.render_height = render_height;
        inputs.display_width = display_width;
        inputs.display_height = display_height;
        inputs.projection =
            math::perspective_reversed(1.0f, static_cast<float>(render_width) / render_height, 0.1f, 500.0f);
        inputs.delta_seconds = 1.0f / 60.0f;
        inputs.reset = reset;
        return inputs;
    }

    // A device's format_support that has every use but the ones @p lacking
    // names for @p format.
    re::format_support_query support_without(gpu::texture_format format = gpu::texture_format::r8_uint,
                                             gpu::texture_usage lacking = 0)
    {
        return [format, lacking](gpu::texture_format asked) -> gpu::texture_usage
        {
            const gpu::texture_usage all = gpu::texture_usage_sampled | gpu::texture_usage_storage |
                                           gpu::texture_usage_storage_read | gpu::texture_usage_storage_atomic;
            return asked == format ? (all & ~lacking) : all;
        };
    }
} // namespace

TEST_CASE("fsr3 frame interpolation constants: a frame's sizes and rectangle are ffxFrameInterpolationDispatch's")
{
    const re::fsr3_fi_constants constants = re::fsr3_fi_frame_constants(frame_inputs(960, 540, 1920, 1080, false));
    CHECK(constants.render_size == std::array<int32_t, 2>{960, 540});
    CHECK(constants.max_render_size == std::array<int32_t, 2>{960, 540});
    CHECK(constants.display_size == std::array<int32_t, 2>{1920, 1080});
    CHECK(constants.display_size_rcp[0] == doctest::Approx(1.0f / 1920.0f));
    CHECK(constants.display_size_rcp[1] == doctest::Approx(1.0f / 1080.0f));
    // FSR 3 interpolates the whole display.
    CHECK(constants.interpolation_rect_base == std::array<int32_t, 2>{0, 0});
    CHECK(constants.interpolation_rect_size == std::array<int32_t, 2>{1920, 1080});
    CHECK(constants.upscaler_target_size == std::array<int32_t, 2>{1920, 1080});
    CHECK(constants.mode == 0);
    CHECK(constants.reset == 0);
    // No HUD-less image and FidelityFX's default distortion field.
    CHECK(constants.hudless_attached_factor == 0);
    CHECK(constants.distortion_field_size == std::array<int32_t, 2>{1, 1});
    // The optical flow scale and block size ffx_fsr3.cpp hands the dispatch.
    CHECK(constants.optical_flow_scale[0] == doctest::Approx(1.0f / 1920.0f));
    CHECK(constants.optical_flow_scale[1] == doctest::Approx(1.0f / 1080.0f));
    CHECK(constants.optical_flow_block_size == 8);
    CHECK(constants.dispatch_flags == 0u);
    // The composition is gamma-encoded: FidelityFX's sRGB transfer function.
    CHECK(constants.back_buffer_transfer_function == 0u);
    CHECK(constants.delta_time == doctest::Approx(1.0f / 60.0f));

    CHECK(re::fsr3_fi_frame_constants(frame_inputs(960, 540, 1920, 1080, true)).reset == 1);
    re::fsr3_fi_frame_inputs long_frame = frame_inputs(64, 64, 64, 64, false);
    long_frame.delta_seconds = 3.0f;
    CHECK(re::fsr3_fi_frame_constants(long_frame).delta_time == 1.0f);
}

TEST_CASE("fsr3 frame interpolation constants: the depth factors and field of view are FidelityFX's for the camera")
{
    constexpr float near_plane = 0.1f;
    constexpr float far_plane = 500.0f;
    constexpr float fov_y = 1.0f;
    constexpr float aspect = 16.0f / 9.0f;
    re::fsr3_fi_frame_inputs inputs = frame_inputs(1600, 900, 1600, 900, false);
    inputs.projection = math::perspective_reversed(fov_y, aspect, near_plane, far_plane);
    const re::fsr3_fi_constants constants = re::fsr3_fi_frame_constants(inputs);

    const std::array<float, 4> expected = reference_depth_factors(near_plane, far_plane, fov_y, aspect);
    for (std::size_t i = 0; i < 4; ++i)
    {
        CAPTURE(i);
        CHECK(constants.device_to_view_depth[i] == doctest::Approx(expected[i]).epsilon(1e-5));
    }
    // ffxFrameInterpolationDispatch's fTanHalfFOV: the tangent of half the
    // horizontal field of view the vertical one and the aspect give.
    const float horizontal = std::atan(std::tan(fov_y / 2.0f) * aspect) * 2.0f;
    CHECK(constants.tan_half_fov == doctest::Approx(std::tan(horizontal * 0.5f)).epsilon(1e-5));
    // The planes the factors map depth 1 and 0 to.
    CHECK(constants.camera_near == doctest::Approx(near_plane).epsilon(1e-4));
    CHECK(constants.camera_far == doctest::Approx(far_plane).epsilon(1e-3));
}

TEST_CASE("fsr3 frame interpolation constants: the jitter is in render pixels and the motion vectors point back")
{
    re::fsr3_fi_frame_inputs inputs = frame_inputs(800, 400, 800, 400, false);
    // Half a pixel right and a quarter up, in NDC units of the render
    // target, y up.
    inputs.jitter_ndc = math::vec2{2.0f * 0.5f / 800.0f, 2.0f * 0.25f / 400.0f};
    const re::fsr3_fi_constants constants = re::fsr3_fi_frame_constants(inputs);
    CHECK(constants.jitter[0] == doctest::Approx(0.5f));
    CHECK(constants.jitter[1] == doctest::Approx(-0.25f));
    // The velocity pass writes current minus previous UV; FidelityFX reads
    // the offset to the previous position, in UV.
    CHECK(constants.motion_vector_scale == std::array<float, 2>{-1.0f, -1.0f});
}

TEST_CASE("fsr3 frame interpolation constants: the inpainting pyramids dispatch ffxSpdSetup's work groups and levels")
{
    for (const auto& [width, height] : std::vector<std::array<uint32_t, 2>>{
             {1920, 1080}, {960, 540}, {640, 360}, {64, 64}, {65, 1}, {1, 1}, {4096, 2160}, {8192, 8192}})
    {
        CAPTURE(width);
        CAPTURE(height);
        const re::fsr3_fi_pyramid_dispatch expected = reference_spd_setup(width, height);
        const re::fsr3_fi_pyramid_dispatch dispatch = re::fsr3_fi_pyramid_setup(width, height);
        CHECK(dispatch.groups_x == expected.groups_x);
        CHECK(dispatch.groups_y == expected.groups_y);
        CHECK(dispatch.constants.num_work_groups == expected.constants.num_work_groups);
        CHECK(dispatch.constants.mips == expected.constants.mips);
        CHECK(dispatch.constants.work_group_offset == expected.constants.work_group_offset);
        // The display's pyramid, from half the display, has a level for
        // every one the downsample writes, within the kernels' 13.
        CHECK(re::fsr3_fi_pyramid_mip_count(width, height) >= dispatch.constants.mips);
        CHECK(re::fsr3_fi_pyramid_mip_count(width, height) <= re::fsr3_fi_pyramid_levels);
    }
    CHECK(re::fsr3_fi_pyramid_setup(0, 10).groups_x == 0);
    // A full chain from 960 x 540: 960, 480, ..., 1.
    CHECK(re::fsr3_fi_pyramid_mip_count(1920, 1080) == 10);
    CHECK(re::fsr3_fi_pyramid_mip_count(1, 1) == 1);
}

TEST_CASE("fsr3 frame interpolation: a device without compute or a storage use it needs is named")
{
    CHECK(re::fsr3_frame_generation_device_problem(true, support_without()).empty());
    CHECK(re::fsr3_frame_generation_device_problem(false, support_without()) == "the device has no compute shaders");

    const std::string atomics = re::fsr3_frame_generation_device_problem(
        true, support_without(gpu::texture_format::r32_uint, gpu::texture_usage_storage_atomic));
    CHECK(atomics.find("r32_uint (storage atomics)") != std::string::npos);

    const std::string reads = re::fsr3_frame_generation_device_problem(
        true, support_without(gpu::texture_format::rgba16_float, gpu::texture_usage_storage_read));
    CHECK(reads.find("rgba16_float (storage reads)") != std::string::npos);

    const std::string storage = re::fsr3_frame_generation_device_problem(
        true, support_without(gpu::texture_format::rg8_unorm, gpu::texture_usage_storage));
    CHECK(storage.find("rg8_unorm (storage)") != std::string::npos);

    for (const re::upscaler_format_need& need : re::fsr3_fi_format_needs())
    {
        CAPTURE(need.name);
        CHECK((need.usage & gpu::texture_usage_storage) != 0);
    }
}

TEST_CASE("shader compiler: an include is found beside its file, from the root, then under a vendored root")
{
    // FidelityFX's frame interpolation headers include the downsampler by
    // its path from the SDK's root.
    CHECK(gpu::resolve_shader_include(
              "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_compute_inpainting_pyramid.h", "spd/ffx_spd.h") ==
          "vendor/fsr3/spd/ffx_spd.h");
    CHECK(gpu::resolve_shader_include(
              "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_compute_inpainting_pyramid.h",
              "ffx_frameinterpolation_common.h") == "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_common.h");
    CHECK(gpu::resolve_shader_include("vendor/fsr3/ffx_core.h", "ffx_core_hlsl.h") == "vendor/fsr3/ffx_core_hlsl.h");
    // The engine's own shaders include from the library's root.
    CHECK(gpu::resolve_shader_include("passes/fsr3_fi_setup.hlsl", "include/bindings.hlsli") ==
          "include/bindings.hlsli");
    CHECK(gpu::resolve_shader_include({}, "include/fsr3_frame_interpolation.hlsli") ==
          "include/fsr3_frame_interpolation.hlsli");
    CHECK(gpu::resolve_shader_include("passes/fsr3_fi_setup.hlsl", "no/such/file.hlsli").empty());

    // The files a kernel reads, every header FidelityFX's include, and the
    // downsampler through the vendored root.
    const std::vector<std::string> files =
        gpu::shader_dependencies("passes/fsr3_fi_game_vector_field_inpainting_pyramid.hlsl");
    for (const char* file : {"include/fsr3_frame_interpolation.hlsli",
                             "vendor/fsr3/ffx_core.h",
                             "vendor/fsr3/ffx_core_hlsl.h",
                             "vendor/fsr3/ffx_core_gpu_common.h",
                             "vendor/fsr3/ffx_common_types.h",
                             "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_common.h",
                             "vendor/fsr3/spd/ffx_spd.h"})
    {
        CAPTURE(file);
        CHECK(std::find(files.begin(), files.end(), file) != files.end());
    }
}

TEST_CASE("fsr3 frame interpolation kernels: every kernel compiles for Vulkan and Direct3D 12" *
          doctest::skip(!gpu::has_shader_compiler))
{
    for (const char* kernel : fsr3_kernels)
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
}

TEST_CASE("fsr3 frame interpolation kernels: the constant blocks are laid out as the C++ side writes them" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // fsr3_fi_constants as the kernels declare it: FidelityFX's cbFI, 27
    // members.
    const std::vector<uint32_t> expected{
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, render_size)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, display_size)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, display_size_rcp)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, camera_near)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, camera_far)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, upscaler_target_size)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, mode)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, reset)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, device_to_view_depth)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, delta_time)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, hudless_attached_factor)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, distortion_field_size)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, optical_flow_scale)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, optical_flow_block_size)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, dispatch_flags)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, max_render_size)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, optical_flow_half_res_mode)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, num_instances)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, interpolation_rect_base)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, interpolation_rect_size)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, debug_bar_color)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, back_buffer_transfer_function)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, min_max_luminance)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, tan_half_fov)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, pad)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, jitter)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_constants, motion_vector_scale)),
    };
    const std::vector<uint32_t> pyramid_expected{
        static_cast<uint32_t>(offsetof(re::fsr3_fi_pyramid_constants, mips)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_pyramid_constants, num_work_groups)),
        static_cast<uint32_t>(offsetof(re::fsr3_fi_pyramid_constants, work_group_offset)),
    };

    // Every kernel of FidelityFX's reads the block; the two pyramids read
    // their own too. The engine's own kernels read neither.
    for (std::size_t index = 1; index + 1 < fsr3_kernels.size(); ++index)
    {
        const std::string kernel = fsr3_kernels[index];
        INFO(kernel);
        const std::map<uint32_t, std::vector<uint32_t>> offsets = struct_member_offsets(
            gpu::compile_library_shader(kernel, gpu::shader_stage::compute, {}, gpu::shader_target::spirv));
        bool constants = false;
        bool pyramid_constants = false;
        for (const auto& [id, members] : offsets)
        {
            constants = constants || members == expected;
            pyramid_constants = pyramid_constants || members == pyramid_expected;
        }
        CHECK(constants);
        CHECK(pyramid_constants == (kernel.find("pyramid") != std::string::npos));
    }
}

TEST_CASE("fsr3 frame interpolation: the generator's pipelines bind what its kernels declare")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    // The null device holds every pipeline to what its SPIR-V binds, so a
    // layout that leaves out or mistypes a kernel's binding throws here.
    re::fsr3_frame_generator generator{device};
    CHECK(std::string{generator.name()} == re::builtin_passes::frame_generation);
}
