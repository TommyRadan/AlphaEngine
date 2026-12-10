// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/animation_texture.hpp>
#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/animated_instances.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/animated_instance_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/instance_culling.hpp>
#include <rendering_engine/passes/shadow_casters.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/renderables/draw_item.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // An animation texture's clips without its texels: a looping walk of
    // 31 rows over a second and a run of 21 rows over half a second after
    // it, each with a box of its own.
    assets::animation_texture two_clips()
    {
        assets::animation_texture texture;
        texture.kind = assets::animation_texture_kind::palette;
        texture.entries = 2;
        texture.width = 6;
        texture.height = 52;
        assets::animation_texture_clip walk;
        walk.name = "walk";
        walk.duration = 1.0f;
        walk.first_frame = 0;
        walk.frame_count = 31;
        walk.bounds = core::math::aabb{core::math::vec3{-0.5f, -0.5f, 0.0f}, core::math::vec3{0.5f, 0.5f, 2.0f}};
        assets::animation_texture_clip run;
        run.name = "run";
        run.duration = 0.5f;
        run.first_frame = 31;
        run.frame_count = 21;
        run.bounds = core::math::aabb{core::math::vec3{-0.75f, -0.25f, 0.0f}, core::math::vec3{0.25f, 1.0f, 1.75f}};
        texture.clips = {walk, run};
        return texture;
    }

    struct shadow_layouts
    {
        explicit shadow_layouts(rendering_engine::gpu::device& on) : device(&on)
        {
            rendering_engine::gpu::bind_group_layout_entry entry{0,
                                                                 rendering_engine::gpu::binding_kind::uniform_buffer};
            entry.has_dynamic_offset = true;
            rendering_engine::gpu::bind_group_layout_descriptor light_descriptor{};
            light_descriptor.entries.push_back(entry);
            light = on.create_bind_group_layout(light_descriptor);
            draw = on.create_bind_group_layout(rendering_engine::draw_data_layout_descriptor());
        }

        ~shadow_layouts()
        {
            device->destroy(light);
            device->destroy(draw);
        }

        shadow_layouts(const shadow_layouts&) = delete;
        shadow_layouts& operator=(const shadow_layouts&) = delete;
        shadow_layouts(shadow_layouts&&) = delete;
        shadow_layouts& operator=(shadow_layouts&&) = delete;

        rendering_engine::gpu::device* device;
        rendering_engine::gpu::bind_group_layout light{};
        rendering_engine::gpu::bind_group_layout draw{};
    };
} // namespace

TEST_CASE("animated instances: a clip's row follows the animation texture's own row at every speed and phase")
{
    const assets::animation_texture texture = two_clips();
    for (const bool loop : {true, false})
    {
        for (const float speed : {1.0f, 2.0f, 0.5f})
        {
            for (std::size_t clip = 0; clip < texture.clips.size(); ++clip)
            {
                const float phase = 0.0625f;
                const core::math::vec4 record =
                    rendering_engine::make_instance_clip(texture.clips[clip], speed, phase, loop);
                for (const float elapsed : {0.0f, 0.1f, 0.2499f, 0.3f, 0.7f, 1.3f, 2.6f})
                {
                    const float expected =
                        static_cast<float>(texture.clips[clip].first_frame) +
                        assets::animation_texture_row(texture.clips[clip], elapsed * speed + phase, loop);
                    CAPTURE(loop);
                    CAPTURE(speed);
                    CAPTURE(clip);
                    CAPTURE(elapsed);
                    CHECK(rendering_engine::instance_clip_row(record, elapsed) ==
                          doctest::Approx(expected).epsilon(1e-4));
                }
            }
        }
    }
}

TEST_CASE("animated instances: an animation's box holds its clips, and a blend holds both and its weight")
{
    const assets::animation_texture texture = two_clips();
    rendering_engine::instance_animation animation =
        rendering_engine::make_instance_animation(texture, 0, 1.0f, 0.0f, true);
    CHECK(animation.bounds_min.x == doctest::Approx(-0.5f));
    CHECK(animation.bounds_max.z == doctest::Approx(2.0f));
    CHECK(animation.bounds_min.w == doctest::Approx(0.0f));
    CHECK(animation.clip.y == doctest::Approx(31.0f));

    rendering_engine::blend_instance_animation(animation, texture, 1, 1.0f, 0.5f, false, 0.25f);
    CHECK(animation.blend_clip.x == doctest::Approx(31.0f));
    CHECK(animation.blend_clip.y == doctest::Approx(-21.0f));
    CHECK(animation.bounds_min.x == doctest::Approx(-0.75f));
    CHECK(animation.bounds_min.y == doctest::Approx(-0.5f));
    CHECK(animation.bounds_max.y == doctest::Approx(1.0f));
    CHECK(animation.bounds_max.z == doctest::Approx(2.0f));
    CHECK(animation.bounds_min.w == doctest::Approx(0.25f));

    // At speed 0 an instance holds the frame its phase names.
    const rendering_engine::instance_animation held =
        rendering_engine::make_instance_animation(texture, 0, 0.0f, 0.5f, true);
    CHECK(rendering_engine::instance_clip_row(held.clip, 0.0f) == doctest::Approx(15.0f));
    CHECK(rendering_engine::instance_clip_row(held.clip, 100.0f) == doctest::Approx(15.0f));

    // An out-of-range clip plays the first.
    const rendering_engine::instance_animation fallback =
        rendering_engine::make_instance_animation(texture, 7, 1.0f, 0.0f, true);
    CHECK(fallback.clip.x == doctest::Approx(0.0f));
}

TEST_CASE("animated instances: records pack as nine vec4s with the vertex base, and cull by their own box")
{
    const assets::animation_texture texture = two_clips();
    std::vector<rendering_engine::mesh_instance> records(3);
    std::vector<rendering_engine::instance_animation> animations(3);
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        records[i].model.m[12] = static_cast<float>(i) * 2.0f;
        records[i].color = core::math::vec4{0.5f, 0.25f, 1.0f, 1.0f};
        animations[i] = rendering_engine::make_instance_animation(texture, i % 2, 1.0f, static_cast<float>(i), true);
    }
    std::vector<core::math::vec4> packed;
    rendering_engine::pack_animated_instances(records, animations, 1, 3, 4096, packed);
    REQUIRE(packed.size() == 2 * 9);
    // The second instance: its translation in the fourth column, its tint,
    // its clips and its box, the vertex base in the box's last word.
    CHECK(packed[3].x == doctest::Approx(2.0f));
    CHECK(packed[4].y == doctest::Approx(0.25f));
    CHECK(packed[5].x == doctest::Approx(31.0f));
    CHECK(packed[5].w == doctest::Approx(40.0f));
    CHECK(packed[7].x == doctest::Approx(-0.75f));
    CHECK(std::bit_cast<uint32_t>(packed[8].w) == 4096u);
    CHECK(packed[9 + 3].x == doctest::Approx(4.0f));

    rendering_engine::pack_animated_instances(records, animations, 2, 2, 0, packed);
    CHECK(packed.empty());

    // The culling reads a plain record's five vec4s by the geometry's box,
    // and an animated one's nine by the box at its eighth.
    const std::optional<std::array<uint32_t, 4>> plain =
        rendering_engine::instance_cull_layout(sizeof(rendering_engine::mesh_instance));
    REQUIRE(plain.has_value());
    CHECK((*plain)[0] == 5u);
    CHECK((*plain)[1] == 0u);
    const std::optional<std::array<uint32_t, 4>> animated =
        rendering_engine::instance_cull_layout(rendering_engine::animated_instance_stride);
    REQUIRE(animated.has_value());
    CHECK((*animated)[0] == 9u);
    CHECK((*animated)[1] == 7u);
    CHECK_FALSE(rendering_engine::instance_cull_layout(96).has_value());
}

TEST_CASE("animated instances: the render world keeps a draw's animations with its records, or none")
{
    rendering_engine::render_world world;
    const rendering_engine::mesh_proxy_handle proxy =
        world.create_mesh(rendering_engine::mesh_description{}, core::math::mat4{});
    std::vector<rendering_engine::mesh_instance> records(4);
    std::vector<rendering_engine::instance_animation> animations(4);
    animations[2].clip = core::math::vec4{5.0f, 9.0f, 30.0f, 0.0f};
    rendering_engine::mesh_indirect_args args{};
    args.instance_count = 4;

    world.write_mesh_instances(proxy, records, animations, 0, 4, args);
    rendering_engine::mesh_proxy* written = world.mesh(proxy);
    REQUIRE(written != nullptr);
    REQUIRE(written->instances.animations.size() == 4);
    CHECK(written->instances.animations[2].clip.x == doctest::Approx(5.0f));
    written->instances.dirty_begin = 0;
    written->instances.dirty_end = 0;

    // A changed span is copied alone.
    animations[3].clip.x = 7.0f;
    world.write_mesh_instances(proxy, records, animations, 3, 4, args);
    CHECK(written->instances.animations[3].clip.x == doctest::Approx(7.0f));
    CHECK(written->instances.dirty_begin == 3);
    CHECK(written->instances.dirty_end == 4);
    written->instances.dirty_begin = 0;
    written->instances.dirty_end = 0;

    // Without animations the draw is plain again, and copied whole.
    world.write_mesh_instances(proxy, records, 2, 3, args);
    CHECK(written->instances.animations.empty());
    CHECK(written->instances.dirty_begin == 0);
    CHECK(written->instances.dirty_end == 4);

    // Animations of another count are dropped.
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        world.write_mesh_instances(proxy, records, std::span{animations}.first(2), 0, 4, args);
    }
    CHECK(written->instances.animations.empty());
    world.destroy_mesh(proxy);
}

TEST_CASE("animated instance material: palette and vertex variants and their shadow caster build on the device")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);

    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::animated_instance_material_template(rendering_engine::gpu::bind_group_layout{});
    CHECK_FALSE(rendering_engine::validate_material_template(descriptor).has_value());
    CHECK(descriptor.instance_layout.stride == rendering_engine::animated_instance_stride);

    const std::shared_ptr<rendering_engine::material_template> tmpl =
        rendering_engine::animated_instance_material_template(library);
    REQUIRE(tmpl != nullptr);
    CHECK(rendering_engine::animated_instance_material_template(library) == tmpl);
    CHECK(tmpl->has_shadow_caster());

    assets::animation_texture texture = two_clips();
    for (const assets::animation_texture_kind kind :
         {assets::animation_texture_kind::palette, assets::animation_texture_kind::vertices})
    {
        CAPTURE(static_cast<int>(kind));
        texture.kind = kind;
        std::unique_ptr<rendering_engine::material> crowd =
            rendering_engine::make_animated_instance_material(tmpl, texture, nullptr);
        REQUIRE(crowd != nullptr);
        CHECK(crowd->has_keyword("INSTANCED"));
        CHECK(crowd->has_keyword(rendering_engine::animated_instance_material_names::vertices) ==
              (kind == assets::animation_texture_kind::vertices));
        CHECK(crowd->required_vertex_format() == assets::vertex_format::position_uv_normal_tangent_skin);
        CHECK(crowd->pipeline().valid());

        rendering_engine::set_animation_time(*crowd, 12.5f);
        const std::optional<core::math::vec4> animation =
            crowd->parameter(rendering_engine::animated_instance_material_names::animation);
        REQUIRE(animation.has_value());
        CHECK(animation->x == doctest::Approx(12.5f));

        // Its draws cast through its own caster, opaque as it is, which
        // reads the joints and the animated records.
        const shadow_layouts shadow{device};
        rendering_engine::alpha_tested_shadow_pipeline alpha =
            rendering_engine::make_alpha_tested_shadow_pipeline(shadow.light, shadow.draw, {}, {}, {}, {});
        rendering_engine::gpu::buffer_descriptor stream{};
        stream.size = 4 * rendering_engine::animated_instance_stride;
        stream.usage = rendering_engine::gpu::buffer_usage_vertex;
        rendering_engine::draw_item item{};
        item.mat = crowd.get();
        item.instance_buffer = device.create_buffer(stream);
        item.instance_stride = rendering_engine::animated_instance_stride;
        rendering_engine::prepare_alpha_tested_shadow_pipeline(device, alpha, item);
        REQUIRE(alpha.template_casters.size() == 1);
        CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, item).valid());

        // A plain instanced draw of an opaque material keeps the shared
        // instanced caster.
        rendering_engine::draw_item plain = item;
        plain.instance_stride = sizeof(rendering_engine::mesh_instance);
        CHECK_FALSE(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, plain).valid());
        CHECK(device.pipeline_errors().empty());
        rendering_engine::destroy_alpha_tested_shadow_pipeline(device, alpha);
        device.destroy(item.instance_buffer);
    }
    CHECK(device.pipeline_errors().empty());
    library.quit();
}
