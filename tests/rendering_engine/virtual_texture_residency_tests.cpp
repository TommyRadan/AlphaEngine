// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <vector>

#include <assets/virtual_texture.hpp>
#include <rendering_engine/resources/virtual_texture_residency.hpp>

namespace
{
    using rendering_engine::virtual_page_demand;
    using rendering_engine::virtual_page_request;

    // Four levels: 8, 4, 2 and 1 pages across.
    assets::virtual_texture_layout four_levels()
    {
        return *assets::plan_virtual_texture(64, 64, 8, 1, assets::color_space::srgb);
    }

    std::vector<virtual_page_request> request(rendering_engine::virtual_texture_residency& residency,
                                              const std::vector<virtual_page_request>& pages,
                                              std::uint64_t frame,
                                              std::size_t max_loads = 16)
    {
        std::vector<virtual_page_demand> demands;
        for (const virtual_page_request& page : pages)
        {
            demands.push_back({page, 1});
        }
        std::vector<virtual_page_request> loads;
        residency.request(demands, frame, max_loads, loads);
        return loads;
    }

    // Loads every page @p residency asks for, frame after frame from
    // @p frame, until it asks for none; the frame after the last.
    std::uint64_t settle(rendering_engine::virtual_texture_residency& residency,
                         const std::vector<virtual_page_request>& pages,
                         std::uint64_t frame)
    {
        for (int round = 0; round < 16; ++round, ++frame)
        {
            const std::vector<virtual_page_request> loads = request(residency, pages, frame);
            if (loads.empty())
            {
                return frame;
            }
            for (const virtual_page_request& load : loads)
            {
                REQUIRE(residency.place(load, frame).has_value());
            }
        }
        FAIL("the residency never settled");
        return frame;
    }
} // namespace

TEST_CASE("virtual texture residency: a feedback texel round-trips the page it names")
{
    const virtual_page_request page{3, {5, 1234, 4095}};
    const std::uint32_t texel = rendering_engine::encode_virtual_feedback(page.texture, page.page);
    const std::optional<virtual_page_request> decoded = rendering_engine::decode_virtual_feedback(texel);
    REQUIRE(decoded.has_value());
    CHECK(*decoded == page);
    CHECK_FALSE(rendering_engine::decode_virtual_feedback(0u).has_value());
    // The texture's field is never 0 for a page, even texture 0 at level 0, page (0, 0).
    CHECK(rendering_engine::encode_virtual_feedback(0, {0, 0, 0}) != 0u);
}

TEST_CASE("virtual texture residency: feedback is counted per page, most named first")
{
    const std::uint32_t a = rendering_engine::encode_virtual_feedback(0, {0, 1, 1});
    const std::uint32_t b = rendering_engine::encode_virtual_feedback(1, {2, 0, 0});
    const std::vector<std::uint32_t> texels{a, 0u, b, b, a, b, 0u};
    std::vector<virtual_page_demand> demands;
    rendering_engine::collect_virtual_requests(texels, demands);
    REQUIRE(demands.size() == 2);
    CHECK(demands[0].request.texture == 1);
    CHECK(demands[0].texels == 3);
    CHECK(demands[1].request.page == assets::virtual_page{0, 1, 1});
    CHECK(demands[1].texels == 2);
}

TEST_CASE("virtual texture residency: a texture's last level comes first, then each page's coarsest missing ancestor")
{
    rendering_engine::virtual_texture_residency residency;
    residency.init(8);
    const std::optional<std::uint32_t> texture = residency.add_texture(four_levels());
    REQUIRE(texture.has_value());

    // Nothing is resident: the root alone, whatever is asked, since every
    // other page's coarsest missing ancestor is the root.
    std::vector<virtual_page_request> loads = request(residency, {{*texture, {0, 5, 6}}}, 1);
    REQUIRE(loads.size() == 1);
    CHECK(loads[0].page == assets::virtual_page{3, 0, 0});
    REQUIRE(residency.place(loads[0], 1).has_value());

    // Then the page's ancestors one level at a time.
    loads = request(residency, {{*texture, {0, 5, 6}}}, 2);
    REQUIRE(loads.size() == 1);
    CHECK(loads[0].page == assets::virtual_page{2, 1, 1});

    // A pending page is not asked for again.
    residency.mark_pending(loads[0]);
    CHECK(request(residency, {{*texture, {0, 5, 6}}}, 3).empty());
    residency.cancel_pending(loads[0]);
    CHECK(request(residency, {{*texture, {0, 5, 6}}}, 3).size() == 1);

    // Coarser loads go first, and at most the number asked for.
    loads = request(residency, {{*texture, {1, 0, 0}}, {*texture, {2, 1, 0}}}, 4, 1);
    REQUIRE(loads.size() == 1);
    CHECK(loads[0].page.level == 2);
}

TEST_CASE("virtual texture residency: the page table falls back to the nearest resident ancestor")
{
    rendering_engine::virtual_texture_residency residency;
    residency.init(4);
    const std::uint32_t texture = *residency.add_texture(four_levels());
    settle(residency, {{texture, {1, 3, 2}}}, 1);

    // Resident: the root (level 3), (2, 1, 1) and (1, 3, 2).
    REQUIRE(residency.slot_of({texture, {1, 3, 2}}).has_value());
    const std::uint32_t slot = *residency.slot_of({texture, {1, 3, 2}});
    const std::uint32_t own = rendering_engine::virtual_page_table_entry(slot % 4, slot / 4, 1);
    CHECK(residency.page_table(texture, 1)[2 * 4 + 3] == own);
    // Level 0 under it falls back to it.
    CHECK(residency.page_table(texture, 0)[4 * 8 + 6] == own);
    CHECK(residency.page_table(texture, 0)[5 * 8 + 7] == own);
    // A page of level 1 beside it falls back to level 2's (1, 1)...
    const std::uint32_t level2 = *residency.slot_of({texture, {2, 1, 1}});
    CHECK(residency.page_table(texture, 1)[2 * 4 + 2] ==
          rendering_engine::virtual_page_table_entry(level2 % 4, level2 / 4, 2));
    // ...and one under another level 2 page to the root.
    const std::uint32_t root = *residency.slot_of({texture, {3, 0, 0}});
    CHECK(residency.page_table(texture, 0)[0] == rendering_engine::virtual_page_table_entry(root % 4, root / 4, 3));

    // The dirty rectangle of level 0 covers what changed; clearing empties it.
    CHECK_FALSE(residency.dirty_rect(texture, 0).empty());
    residency.clear_dirty(texture);
    CHECK(residency.dirty_rect(texture, 0).empty());
}

TEST_CASE(
    "virtual texture residency: the least recently used page is evicted, finer before coarser, never the last level")
{
    rendering_engine::virtual_texture_residency residency;
    // Four slots: the root and three more.
    residency.init(2);
    const std::uint32_t texture = *residency.add_texture(four_levels());
    std::uint64_t frame = settle(residency, {{texture, {1, 0, 0}}}, 1);
    // Resident: root, (2, 0, 0), (1, 0, 0) — one slot free.
    CHECK(residency.stats().resident_pages == 3);

    // Ask for a page under another level 2 page: (2, 1, 1) takes the free slot,
    // then (1, 3, 3) has to evict; (1, 0, 0) and (2, 0, 0) were last used in the
    // same frame, and the finer one goes.
    frame = settle(residency, {{texture, {1, 3, 3}}}, frame + 1);
    CHECK(residency.slot_of({texture, {3, 0, 0}}).has_value());
    CHECK(residency.slot_of({texture, {2, 1, 1}}).has_value());
    CHECK(residency.slot_of({texture, {1, 3, 3}}).has_value());
    CHECK_FALSE(residency.slot_of({texture, {1, 0, 0}}).has_value());
    CHECK(residency.slot_of({texture, {2, 0, 0}}).has_value());
    CHECK(residency.stats().evictions == 1);

    // Level 1's (0, 0) falls back to level 2 again.
    const std::uint32_t level2 = *residency.slot_of({texture, {2, 0, 0}});
    CHECK(residency.page_table(texture, 1)[0] == rendering_engine::virtual_page_table_entry(level2 % 2, level2 / 2, 2));

    // Every slot used in this frame: nothing is placed.
    std::vector<virtual_page_request> loads;
    std::vector<virtual_page_demand> demands{{{texture, {2, 0, 0}}, 1}, {{texture, {1, 3, 3}}, 1}};
    residency.request(demands, frame, 16, loads);
    CHECK(loads.empty());
    CHECK_FALSE(residency.place({texture, {2, 1, 0}}, frame).has_value());
}

TEST_CASE("virtual texture residency: textures are registered up to the feedback's limit and removed with their pages")
{
    rendering_engine::virtual_texture_residency residency;
    residency.init(4);
    for (std::uint32_t i = 0; i < rendering_engine::max_virtual_textures; ++i)
    {
        CHECK(residency.add_texture(four_levels()) == std::optional<std::uint32_t>{i});
    }
    CHECK_FALSE(residency.add_texture(four_levels()).has_value());

    settle(residency, {{2, {2, 0, 0}}}, 1);
    CHECK(residency.slot_of({2, {2, 0, 0}}).has_value());
    residency.remove_texture(2);
    CHECK_FALSE(residency.has_texture(2));
    CHECK(residency.stats().textures == rendering_engine::max_virtual_textures - 1);
    // The id is free again, with nothing resident.
    CHECK(residency.add_texture(four_levels()) == std::optional<std::uint32_t>{2});
    CHECK_FALSE(residency.slot_of({2, {2, 0, 0}}).has_value());
}
