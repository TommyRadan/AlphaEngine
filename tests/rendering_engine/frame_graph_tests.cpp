// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <deque>
#include <string>
#include <vector>

#include <rendering_engine/passes/frame_graph.hpp>

using rendering_engine::compile_frame_graph;
using rendering_engine::compiled_graph;
using rendering_engine::graph_pass;
using rendering_engine::pass_io_builder;
using rendering_engine::planned_transition;
using rendering_engine::gpu::resource_state;

namespace
{
    // A list of passes under construction: each pass's declarations live as long as the list.
    struct test_list
    {
        std::deque<pass_io_builder> declarations;
        std::vector<graph_pass> passes;
        std::vector<std::string> imported{"swapchain"};

        pass_io_builder& add(std::string_view name, bool enabled = true)
        {
            pass_io_builder& io = declarations.emplace_back();
            passes.push_back({name, enabled, &io});
            return io;
        }

        compiled_graph compile() const
        {
            return compile_frame_graph(passes, imported);
        }
    };
} // namespace

TEST_CASE("frame graph: a pass whose output nothing reads is culled")
{
    test_list list;
    list.add("scene").write("color");
    list.add("unused").write("velocity");
    auto& out = list.add("present");
    out.read("color");
    out.write("swapchain");

    const compiled_graph graph = list.compile();
    CHECK(graph.runs == std::vector<bool>{true, false, true});
    CHECK(graph.culled == std::vector<bool>{false, true, false});
    CHECK(graph.culled_count() == 1);
}

TEST_CASE("frame graph: disabling the only reader culls the passes that feed it")
{
    test_list list;
    list.add("scene").write("color");
    auto& velocity = list.add("velocity");
    velocity.read("color");
    velocity.write("velocity");
    auto& taa = list.add("taa", false);
    taa.read("velocity");
    taa.read("color");
    taa.write("resolve");
    auto& out = list.add("present");
    out.read("color");
    out.read_optional("resolve");
    out.write("swapchain");

    const compiled_graph graph = list.compile();
    CHECK(graph.runs == std::vector<bool>{true, false, false, true});
    // A disabled pass is not culled: it was never going to run.
    CHECK(graph.culled == std::vector<bool>{false, true, false, false});
}

TEST_CASE("frame graph: a pass that declares nothing or declares side effects is never culled")
{
    test_list list;
    list.add("silent");
    list.add("readback").side_effects();
    list.passes.push_back({"undeclared", true, nullptr});

    const compiled_graph graph = list.compile();
    CHECK(graph.runs == std::vector<bool>{true, true, true});
    CHECK(graph.culled_count() == 0);
}

TEST_CASE("frame graph: a write that does not read the resource ends the need for earlier producers")
{
    test_list list;
    list.add("early").write("color");
    list.add("clear").write("color");
    auto& blend = list.add("blend");
    blend.read("color");
    blend.write("color");
    auto& out = list.add("present");
    out.read("color");
    out.write("swapchain");

    const compiled_graph graph = list.compile();
    CHECK(graph.runs == std::vector<bool>{false, true, true, true});
}

TEST_CASE("frame graph: an unordered read keeps another pass's writer, but not the reader's own history")
{
    test_list list;
    auto& prepass = list.add("prepass");
    prepass.read_unordered("view");
    prepass.write("depth");
    auto& scene = list.add("scene");
    scene.read_optional("depth");
    scene.write("view");
    scene.write("color");
    auto& history = list.add("history");
    history.read("color");
    history.read_unordered("history");
    history.write("history");
    auto& out = list.add("present");
    out.read("color");
    out.write("swapchain");

    const compiled_graph graph = list.compile();
    CHECK(graph.runs == std::vector<bool>{true, true, false, true});
}

TEST_CASE("frame graph: a pass kept for an unordered read keeps what it reads")
{
    test_list list;
    list.add("source").write("a");
    auto& user = list.add("user");
    user.read("a");
    user.write("b");
    auto& out = list.add("present");
    out.read_unordered("b");
    out.write("swapchain");

    const compiled_graph graph = list.compile();
    CHECK(graph.runs == std::vector<bool>{true, true, true});
}

TEST_CASE("frame graph: each pass enters with its declared states and the frame ends at rest")
{
    test_list list;
    auto& scene = list.add("scene");
    scene.write("color", resource_state::render_target);
    scene.write("depth", resource_state::depth_write);
    auto& sky = list.add("skybox");
    sky.read("color");
    sky.write("color", resource_state::render_target);
    auto& tonemap = list.add("tonemap");
    tonemap.read("color", resource_state::shader_read);
    tonemap.write("swapchain");

    const compiled_graph graph = list.compile();
    CHECK(graph.barriers[0] == std::vector<planned_transition>{
                                   {"color", resource_state::shader_read, resource_state::render_target},
                                   {"depth", resource_state::shader_read, resource_state::depth_write},
                               });
    // The skybox loads the colour the scene pass drew, write after write;
    // the depth it does not declare goes back to rest on the way in.
    CHECK(graph.barriers[1] == std::vector<planned_transition>{
                                   {"color", resource_state::render_target, resource_state::render_target},
                                   {"depth", resource_state::depth_write, resource_state::shader_read},
                               });
    CHECK(graph.barriers[2] == std::vector<planned_transition>{
                                   {"color", resource_state::render_target, resource_state::shader_read},
                               });
    CHECK(graph.final_barrier.empty());
}

TEST_CASE("frame graph: a culled pass plans no barrier and leaves nothing to rest")
{
    test_list list;
    list.add("scene").write("color", resource_state::render_target);
    list.add("unused").write("velocity", resource_state::render_target);
    auto& out = list.add("present");
    out.read("color", resource_state::shader_read);
    out.write("swapchain");

    const compiled_graph graph = list.compile();
    CHECK(graph.barriers[1].empty());
    CHECK(graph.barriers[2] == std::vector<planned_transition>{
                                   {"color", resource_state::render_target, resource_state::shader_read},
                               });
    CHECK(graph.final_barrier.empty());
}

TEST_CASE("frame graph: a state the last pass declares returns to rest at the end of the frame")
{
    test_list list;
    auto& out = list.add("present");
    out.write("swapchain");
    out.write("ui_mask", resource_state::render_target);

    const compiled_graph graph = list.compile();
    CHECK(graph.final_barrier == std::vector<planned_transition>{
                                     {"ui_mask", resource_state::render_target, resource_state::shader_read},
                                 });
}

TEST_CASE("frame graph: a transient lives from the pass that creates it to the last pass that reads it")
{
    using rendering_engine::graph_transient;
    using rendering_engine::resource_key;
    using rendering_engine::transient_texture_desc;
    using rendering_engine::gpu::texture;
    constexpr resource_key<texture> blur{"blur"};
    constexpr resource_key<texture> unused{"unused"};
    constexpr transient_texture_desc half{rendering_engine::gpu::texture_format::rgba16_float, 1, false};

    test_list list;
    list.add("scene").write("color");
    auto& bloom = list.add("bloom");
    bloom.read("color");
    bloom.create(blur, half);
    bloom.write("color");
    list.add("noise").create(unused, half);
    auto& lens = list.add("lens");
    lens.read("color");
    lens.read(blur, resource_state::shader_read);
    lens.write("color");
    auto& out = list.add("present");
    out.read("color");
    out.write("swapchain");

    const compiled_graph graph = list.compile();
    // The pass that only creates a transient nothing reads is culled, and
    // its transient is not allocated.
    CHECK(graph.culled == std::vector<bool>{false, false, true, false, false});
    REQUIRE(graph.transients.size() == 1);
    CHECK(graph.transients[0] == graph_transient{"blur", half, 1, 3});
}

TEST_CASE("frame graph: a transient extent follows the view, rounded as declared and never zero")
{
    using rendering_engine::transient_texture_desc;
    constexpr transient_texture_desc full{};
    constexpr transient_texture_desc half_down{rendering_engine::gpu::texture_format::rgba16_float, 1, false};
    constexpr transient_texture_desc half_up{rendering_engine::gpu::texture_format::rgba16_float, 1, true};
    constexpr transient_texture_desc eighth{rendering_engine::gpu::texture_format::rgba16_float, 3, false};
    CHECK(full.extent(641) == 641);
    CHECK(half_down.extent(641) == 320);
    CHECK(half_up.extent(641) == 321);
    CHECK(eighth.extent(5) == 1);
    CHECK(half_up.extent(1) == 1);
}

TEST_CASE("frame graph: a transient handed on under a name lives as long as that version of the name")
{
    using rendering_engine::graph_transient;
    using rendering_engine::transient_texture_desc;
    constexpr transient_texture_desc full{};

    test_list list;
    list.add("scene").write("color");
    auto& blur = list.add("motion_blur");
    blur.read("color");
    blur.create("color", full);
    auto& bloom = list.add("bloom");
    bloom.read("color");
    bloom.create("bloom_chain", full);
    bloom.write("color");
    auto& tonemap = list.add("tonemap");
    tonemap.read("color");
    tonemap.write("swapchain");
    // A new version of the name: what reads it after this reads another texture.
    list.add("overwrite").write("color");
    auto& late = list.add("late");
    late.read("color");
    late.write("swapchain");

    const compiled_graph graph = list.compile();
    REQUIRE(graph.transients.size() == 2);
    CHECK(graph.transients[0] == graph_transient{"color", full, 1, 3});
    CHECK(graph.transients[1] == graph_transient{"bloom_chain", full, 2, 2});
}

TEST_CASE("frame graph: the dump lists every pass, its entry transitions and every transient with its lifetime")
{
    using rendering_engine::format_frame_graph;
    using rendering_engine::transient_placement;
    using rendering_engine::transient_texture_desc;

    test_list list;
    list.add("scene").write("color", resource_state::render_target);
    list.add("unused").write("velocity");
    list.add("off", false).write("other");
    auto& out = list.add("present");
    out.read("color", resource_state::shader_read);
    out.create("scratch", transient_texture_desc{});
    out.write("swapchain");

    const compiled_graph graph = list.compile();
    const std::vector<std::string> names{"scene", "unused", "off", "present"};
    const std::vector<transient_placement> placements{{"scratch", 640, 360, 0, 256, 4096}};
    const std::string dump = format_frame_graph(graph, names, placements);
    CHECK(dump.find("frame graph: 4 passes, 2 run, 1 culled, 1 disabled") != std::string::npos);
    CHECK(dump.find("unused             culled") != std::string::npos);
    CHECK(dump.find("off                disabled") != std::string::npos);
    CHECK(dump.find("color: shader_read -> render_target") != std::string::npos);
    CHECK(dump.find("color: render_target -> shader_read") != std::string::npos);
    CHECK(dump.find("scratch                  present .. present, 640x360, heap 0 at 256, 4096 bytes") !=
          std::string::npos);
}

TEST_CASE("frame graph: an async compute pass with no producer in the frame joins at its first reader")
{
    using rendering_engine::graph_async_pass;
    test_list list;
    list.add("shadow").write("shadow_map");
    auto& clusters = list.add("clusters");
    clusters.async_compute();
    clusters.write("light_clusters");
    list.add("prepass").write("depth");
    auto& scene = list.add("scene");
    scene.read_optional("shadow_map");
    scene.read_optional("light_clusters");
    scene.read_optional("depth");
    scene.write("swapchain");

    const compiled_graph graph = list.compile();
    REQUIRE(graph.async_passes.size() == 1);
    CHECK(graph.async_passes[0] == graph_async_pass{1, 3});
}

TEST_CASE("frame graph: an async compute pass that reads what an earlier pass writes records in place")
{
    test_list list;
    list.add("depth").write("depth");
    auto& clusters = list.add("clusters");
    clusters.async_compute();
    clusters.read("depth");
    clusters.write("light_clusters");
    auto& scene = list.add("scene");
    scene.read("light_clusters");
    scene.write("swapchain");

    CHECK(list.compile().async_passes.empty());
}

TEST_CASE(
    "frame graph: an async compute pass joins at a later writer of what it reads, or at a pass that declares nothing")
{
    using rendering_engine::graph_async_pass;
    test_list list;
    auto& clusters = list.add("clusters");
    clusters.async_compute();
    clusters.read("lights");
    clusters.write("light_clusters");
    list.add("update_lights").write("lights");
    auto& scene = list.add("scene");
    scene.read("lights");
    scene.read("light_clusters");
    scene.write("swapchain");
    CHECK(list.compile().async_passes == std::vector<graph_async_pass>{{0, 1}});

    test_list opaque;
    auto& async = opaque.add("clusters");
    async.async_compute();
    async.write("light_clusters");
    async.side_effects();
    opaque.add("legacy");
    CHECK(opaque.compile().async_passes == std::vector<graph_async_pass>{{0, 1}});
}

TEST_CASE("frame graph: an async compute pass nothing waits for has no join, and a culled one is not scheduled")
{
    using rendering_engine::graph_async_pass;
    test_list list;
    auto& readback = list.add("readback");
    readback.async_compute();
    readback.side_effects();
    readback.write("histogram");
    auto& unused = list.add("unused");
    unused.async_compute();
    unused.write("nothing_reads_this");
    list.add("present").write("swapchain");
    CHECK(list.compile().async_passes == std::vector<graph_async_pass>{{0, graph_async_pass::no_join}});
}
