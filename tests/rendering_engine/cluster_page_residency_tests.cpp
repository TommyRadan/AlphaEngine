// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

#include <assets/mesh_data.hpp>
#include <rendering_engine/resources/cluster_page_residency.hpp>

namespace
{
    using rendering_engine::cluster_page_ref;
    using rendering_engine::cluster_page_residency;
    using rendering_engine::cluster_page_state;

    // Pages of @p size bytes each with the dependencies given, one group a
    // page.
    assets::cluster_paging paging_of(const std::vector<std::vector<uint32_t>>& dependencies, uint32_t size = 100)
    {
        assets::cluster_paging paging;
        for (uint32_t p = 0; p < dependencies.size(); ++p)
        {
            assets::cluster_page& page = paging.pages.emplace_back();
            page.size = size;
            page.dependencies = dependencies[p];
            page.first_group = p;
            page.group_count = 1;
            assets::cluster_group& group = paging.groups.emplace_back();
            group.page = p;
        }
        return paging;
    }

    // A root, two pages under it, and a page under each of those:
    //   0 <- 1 <- 3
    //   0 <- 2 <- 4
    const std::vector<std::vector<uint32_t>> k_tree = {{}, {0}, {0}, {1}, {2}};

    // Marks every load of @p plan as arrived.
    void arrive(cluster_page_residency& residency, const rendering_engine::cluster_page_plan& plan)
    {
        for (const cluster_page_ref& page : plan.loads)
        {
            residency.loaded(page);
        }
    }

    bool has(const std::vector<cluster_page_ref>& pages, cluster_page_ref page)
    {
        return std::find(pages.begin(), pages.end(), page) != pages.end();
    }
} // namespace

TEST_CASE("cluster page residency: the root pages load unasked, and a page waits for the pages it depends on")
{
    cluster_page_residency residency{1000};
    const auto mesh = residency.add_mesh(paging_of(k_tree));

    auto plan = residency.update();
    REQUIRE(plan.loads.size() == 1);
    CHECK(plan.loads[0] == cluster_page_ref{mesh, 0});
    CHECK(residency.state(mesh, 0) == cluster_page_state::loading);
    CHECK(residency.stats().loading_bytes == 100);
    residency.loaded(plan.loads[0]);
    CHECK(residency.is_resident(mesh, 0));

    // Asking for page 3 asks for page 1 under it; only page 1 can load yet.
    residency.request(mesh, 3, 1.0f);
    plan = residency.update();
    REQUIRE(plan.loads.size() == 1);
    CHECK(plan.loads[0] == cluster_page_ref{mesh, 1});
    CHECK(residency.stats().missing_pages == 2);
    arrive(residency, plan);

    residency.request(mesh, 3, 1.0f);
    plan = residency.update();
    REQUIRE(plan.loads.size() == 1);
    CHECK(plan.loads[0] == cluster_page_ref{mesh, 3});
    arrive(residency, plan);
    CHECK(residency.is_resident(mesh, 3));
    CHECK(residency.stats().resident_pages == 2);
    residency.update();
    CHECK(residency.stats().resident_pages == 3);
    CHECK(residency.stats().resident_bytes == 300);
}

TEST_CASE("cluster page residency: the most wanted pages load first, at most the loading limit at once")
{
    cluster_page_residency residency{1000, 2};
    const auto mesh = residency.add_mesh(paging_of({{}, {0}, {0}, {0}, {0}}));
    arrive(residency, residency.update());

    residency.request(mesh, 1, 1.0f);
    residency.request(mesh, 2, 4.0f);
    residency.request(mesh, 3, 2.0f);
    residency.request(mesh, 4, 3.0f);
    auto plan = residency.update();
    REQUIRE(plan.loads.size() == 2);
    CHECK(plan.loads[0] == cluster_page_ref{mesh, 2});
    CHECK(plan.loads[1] == cluster_page_ref{mesh, 4});

    // A failed load is absent again, and loads when asked anew.
    residency.failed(plan.loads[0]);
    residency.loaded(plan.loads[1]);
    CHECK(residency.state(mesh, 2) == cluster_page_state::absent);
    residency.request(mesh, 2, 4.0f);
    plan = residency.update();
    REQUIRE(!plan.loads.empty());
    CHECK(plan.loads[0] == cluster_page_ref{mesh, 2});
}

TEST_CASE("cluster page residency: the budget evicts the least recently used page no held page depends on")
{
    // Room for the root and two more pages.
    cluster_page_residency residency{300};
    const auto mesh = residency.add_mesh(paging_of(k_tree));
    arrive(residency, residency.update());
    residency.request(mesh, 3, 1.0f);
    arrive(residency, residency.update());
    residency.request(mesh, 3, 1.0f);
    arrive(residency, residency.update());
    REQUIRE(residency.is_resident(mesh, 1));
    REQUIRE(residency.is_resident(mesh, 3));

    // Page 2 is wanted: page 3 goes, since nothing depends on it, not
    // page 1, which page 3 depends on, nor the root.
    residency.request(mesh, 2, 1.0f);
    auto plan = residency.update();
    REQUIRE(plan.loads.size() == 1);
    CHECK(plan.loads[0] == cluster_page_ref{mesh, 2});
    REQUIRE(plan.evictions.size() == 1);
    CHECK(plan.evictions[0] == cluster_page_ref{mesh, 3});
    arrive(residency, plan);
    CHECK(residency.stats().resident_bytes + residency.stats().loading_bytes <= 300);

    // Page 4 is wanted with page 2: page 1, no longer depended on, goes.
    residency.request(mesh, 4, 1.0f);
    plan = residency.update();
    REQUIRE(plan.evictions.size() == 1);
    CHECK(plan.evictions[0] == cluster_page_ref{mesh, 1});
    CHECK(has(plan.loads, {mesh, 4}));
    CHECK(residency.is_resident(mesh, 0));

    // A page asked for this frame is not evicted for another: with page 2
    // and page 4 asked for, page 1 cannot load.
    arrive(residency, plan);
    residency.request(mesh, 4, 1.0f);
    residency.request(mesh, 1, 2.0f);
    plan = residency.update();
    CHECK(plan.loads.empty());
    CHECK(plan.evictions.empty());
}

TEST_CASE("cluster page residency: a smaller budget evicts at the next update, and a mesh removed frees its pages")
{
    cluster_page_residency residency{1000};
    const auto mesh = residency.add_mesh(paging_of(k_tree));
    arrive(residency, residency.update());
    for (int frame = 0; frame < 3; ++frame)
    {
        residency.request(mesh, 3, 1.0f);
        residency.request(mesh, 4, 1.0f);
        arrive(residency, residency.update());
    }
    CHECK(residency.stats().resident_pages == 5);

    residency.set_budget(250);
    auto plan = residency.update();
    CHECK(plan.evictions.size() == 3);
    CHECK(residency.stats().resident_bytes <= 250);
    CHECK(residency.is_resident(mesh, 0));

    // The roots stay whatever the budget.
    residency.set_budget(0);
    residency.update();
    CHECK(residency.is_resident(mesh, 0));

    const auto other = residency.add_mesh(paging_of(k_tree));
    CHECK(other != mesh);
    residency.remove_mesh(mesh);
    CHECK(residency.state(mesh, 0) == cluster_page_state::absent);
    plan = residency.update();
    CHECK(has(plan.loads, {other, 0}));
    // A removed mesh's slot is reused.
    CHECK(residency.add_mesh(paging_of(k_tree)) == mesh);
}

TEST_CASE("cluster page residency: whatever is asked, a held page's dependencies are held and the budget is kept")
{
    // A wider tree: a root, eight pages under it and four under each.
    std::vector<std::vector<uint32_t>> dependencies{{}};
    for (uint32_t p = 1; p <= 8; ++p)
    {
        dependencies.push_back({0});
    }
    for (uint32_t p = 1; p <= 8; ++p)
    {
        for (int child = 0; child < 4; ++child)
        {
            dependencies.push_back({p});
        }
    }
    cluster_page_residency residency{1200, 4};
    const auto mesh = residency.add_mesh(paging_of(dependencies));
    std::mt19937 random{7};
    std::uniform_int_distribution<uint32_t> pick{0, static_cast<uint32_t>(dependencies.size() - 1)};
    for (int frame = 0; frame < 200; ++frame)
    {
        for (int ask = 0; ask < 6; ++ask)
        {
            residency.request(mesh, pick(random), static_cast<float>(ask));
        }
        const auto plan = residency.update();
        // Some loads arrive this frame, the rest the next.
        for (std::size_t i = 0; i < plan.loads.size(); i += 2)
        {
            residency.loaded(plan.loads[i]);
        }
        CHECK(residency.stats().resident_bytes + residency.stats().loading_bytes <= 1200);
        for (uint32_t p = 0; p < dependencies.size(); ++p)
        {
            if (residency.state(mesh, p) == cluster_page_state::absent)
            {
                continue;
            }
            for (const uint32_t dependency : dependencies[p])
            {
                CHECK(residency.is_resident(mesh, dependency));
            }
        }
        for (std::size_t i = 1; i < plan.loads.size(); i += 2)
        {
            residency.loaded(plan.loads[i]);
        }
    }
}

TEST_CASE("cluster page residency: the group table gives a held group its page's base and the rest none")
{
    assets::cluster_paging paging = paging_of(k_tree);
    // A second group in the root page.
    paging.groups.push_back(assets::cluster_group{.page = 0});
    cluster_page_residency residency{1000};
    const auto mesh = residency.add_mesh(paging);
    arrive(residency, residency.update());
    residency.request(mesh, 2, 1.0f);
    arrive(residency, residency.update());

    const std::vector<uint32_t> base{0, 100, 200, 300, 400};
    std::vector<uint32_t> table;
    rendering_engine::write_cluster_group_table(paging, residency, mesh, base, table);
    REQUIRE(table.size() == 6);
    CHECK(table[0] == 0);
    CHECK(table[1] == rendering_engine::cluster_group_absent);
    CHECK(table[2] == 200);
    CHECK(table[3] == rendering_engine::cluster_group_absent);
    CHECK(table[5] == 0);
}

TEST_CASE("cluster page residency: the cut rule draws a cluster in place of its finer group until that group is held")
{
    // Page 0 holds the root group, whose clusters 0 and 1 were simplified
    // from group 1 in page 1; group 1's clusters 2 and 3 are the full level.
    assets::cluster_paging paging = paging_of({{}, {0}});
    paging.group = {0, 0, 1, 1};
    paging.source = {1, 1, assets::no_cluster_group, assets::no_cluster_group};
    cluster_page_residency residency{1000};
    const auto mesh = residency.add_mesh(paging);
    arrive(residency, residency.update());

    // Only the root page held: the coarse clusters stand in for the finer
    // group at any threshold, and the full level is not drawn.
    using rendering_engine::cluster_cut_selected;
    using rendering_engine::cluster_residency_of;
    const auto coarse = cluster_residency_of(paging, residency, mesh, 0);
    CHECK(coarse.present);
    CHECK(coarse.source_absent);
    CHECK(cluster_cut_selected(1.5f, 3.0e38f, 1.0f, coarse));
    const auto fine = cluster_residency_of(paging, residency, mesh, 2);
    CHECK_FALSE(fine.present);
    CHECK_FALSE(cluster_cut_selected(0.0f, 1.5f, 1.0f, fine));

    // The finer page held: it draws where its error is small enough, and the
    // coarse clusters give way to it.
    residency.request(mesh, 1, 1.0f);
    arrive(residency, residency.update());
    const auto coarse_held = cluster_residency_of(paging, residency, mesh, 0);
    CHECK_FALSE(coarse_held.source_absent);
    CHECK_FALSE(cluster_cut_selected(1.5f, 3.0e38f, 1.0f, coarse_held));
    const auto fine_held = cluster_residency_of(paging, residency, mesh, 2);
    CHECK(fine_held.present);
    CHECK_FALSE(fine_held.source_absent);
    CHECK(cluster_cut_selected(0.0f, 1.5f, 1.0f, fine_held));
    // Past the threshold the coarse level draws again.
    CHECK(cluster_cut_selected(1.5f, 3.0e38f, 2.0f, coarse_held));
    CHECK_FALSE(cluster_cut_selected(0.0f, 1.5f, 2.0f, fine_held));
}
