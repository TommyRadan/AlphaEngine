// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/passes/cull_plan.hpp>
#include <rendering_engine/passes/shadow_casters.hpp>
#include <rendering_engine/renderables/draw_item.hpp>
#include <tests/support/test_support.hpp>

namespace math = core::math;

namespace
{
    // An indexed caster with a record, drawn from buffers of ids @p first and
    // @p first + 1, a GPU culling can batch.
    rendering_engine::draw_item cullable_caster(uint64_t first, uint32_t draw_index)
    {
        rendering_engine::draw_item item{};
        item.vertex_buffer.id = first;
        item.index_buffer.id = first + 1;
        item.per_draw_bind_group.id = 7;
        item.draw_index = draw_index;
        item.index_count = 36;
        return item;
    }
} // namespace

TEST_CASE("shadow casters: a shadow view's culling culls a caster with clusters cluster by cluster")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    device.set_draws_indirect(true);
    rendering_engine::shadow_culling culling{device, "shadow culling test", true};

    const std::vector<rendering_engine::draw_item> items{cullable_caster(10, 0), cullable_caster(10, 1)};
    const std::vector<uint32_t> reaching{0, 1};
    const std::vector<math::aabb> bounds(2, math::aabb{math::vec3{-1.0f, -1.0f, -1.0f}, math::vec3{1.0f, 1.0f, 1.0f}});
    const std::vector<uint8_t> bounded{1, 1};
    std::vector<rendering_engine::shadow_caster_clusters> clusters(2);
    clusters[0].buffer.id = 99;
    clusters[0].first = 12;
    clusters[0].count = 5;

    culling.begin();
    culling.add_view(items, reaching, bounds, bounded, nullptr, clusters);
    const std::array<math::mat4, 1> view_projections{math::mat4{1.0f}};
    culling.upload(view_projections);
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    REQUIRE(culling.active());

    const auto members = culling.plan().members();
    REQUIRE(members.size() == 2);
    CHECK(members[0].first_cluster == 12);
    CHECK(members[0].cluster_count == 5);
    // No backface cone in a shadow view: either face casts.
    CHECK((members[0].cluster_flags & rendering_engine::cull_cluster_flags::cone) == 0);
    CHECK(members[1].cluster_count == 0);

    SUBCASE("without clusters every caster is culled whole")
    {
        culling.begin();
        culling.add_view(items, reaching, bounds, bounded, nullptr);
        culling.upload(view_projections);
        for (const rendering_engine::gpu_cull_member& member : culling.plan().members())
        {
            CHECK(member.cluster_count == 0);
        }
    }
}
