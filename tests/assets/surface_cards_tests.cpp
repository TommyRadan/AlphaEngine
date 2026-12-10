// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include <assets/bvh.hpp>
#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/surface_cards.hpp>
#include <core/math/aabb.hpp>

namespace
{
    namespace math = core::math;

    // The twelve triangles of the box from @p lo to @p hi.
    void add_box(std::vector<assets::bvh_triangle>& out, const math::vec3& lo, const math::vec3& hi)
    {
        const auto corner = [&](int i)
        { return math::vec3{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z}; };
        const int faces[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
        for (const auto& f : faces)
        {
            out.push_back({corner(f[0]), corner(f[1]), corner(f[2])});
            out.push_back({corner(f[0]), corner(f[2]), corner(f[3])});
        }
    }

    std::vector<assets::surface_card> cards_of(std::span<const assets::bvh_triangle> triangles,
                                               const math::aabb& bounds,
                                               const assets::surface_card_options& options = {})
    {
        const assets::bvh tree = assets::build_bvh(triangles);
        return assets::place_surface_cards(triangles, tree, bounds, options);
    }

    const assets::surface_card* card_of(const std::vector<assets::surface_card>& cards, uint32_t face)
    {
        const auto it =
            std::find_if(cards.begin(), cards.end(), [face](const assets::surface_card& c) { return c.face == face; });
        return it != cards.end() ? &*it : nullptr;
    }

    std::string_view as_view(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
} // namespace

TEST_CASE("surface cards: a box keeps a card on every face, sized by the face at the texel density")
{
    std::vector<assets::bvh_triangle> triangles;
    add_box(triangles, {0.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 0.5f});
    assets::surface_card_options options;
    options.texels_per_unit = 16.0f;
    const std::vector<assets::surface_card> cards =
        cards_of(triangles, {{0.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 0.5f}}, options);
    REQUIRE(cards.size() == assets::surface_card_faces);
    for (uint32_t face = 0; face < assets::surface_card_faces; ++face)
    {
        CAPTURE(face);
        CHECK(cards[face].face == face);
        CHECK(cards[face].coverage == doctest::Approx(1.0f));
    }
    // +X looks along X: its width spans Y (1 unit), its height Z (half a unit).
    CHECK(cards[0].width == 16);
    CHECK(cards[0].height == 8);
    // +Y: Z then X.
    CHECK(cards[2].width == 8);
    CHECK(cards[2].height == 32);
    // +Z: X then Y.
    CHECK(cards[4].width == 32);
    CHECK(cards[4].height == 16);
    CHECK(cards[5].min == math::vec3{0.0f, 0.0f, 0.0f});
    CHECK(cards[5].max == math::vec3{2.0f, 1.0f, 0.5f});
}

TEST_CASE("surface cards: a side's texels are clamped to the least and the most a card has")
{
    std::vector<assets::bvh_triangle> triangles;
    add_box(triangles, {0.0f, 0.0f, 0.0f}, {100.0f, 0.1f, 1.0f});
    assets::surface_card_options options;
    options.min_texels = 4;
    options.max_texels = 64;
    const std::vector<assets::surface_card> cards =
        cards_of(triangles, {{0.0f, 0.0f, 0.0f}, {100.0f, 0.1f, 1.0f}}, options);
    const assets::surface_card* top = card_of(cards, 4);
    REQUIRE(top != nullptr);
    CHECK(top->width == 64);
    CHECK(top->height == 4);
}

TEST_CASE("surface cards: a flat plane keeps the two cards across it")
{
    const assets::mesh_data plane = assets::mesh_generators::generate(assets::mesh_generators::plane{4.0f, 2.0f, 4, 2});
    const std::vector<assets::surface_card> cards = assets::build_mesh_surface_cards(plane);
    REQUIRE(cards.size() == 2);
    CHECK(assets::surface_card_axis(cards[0].face) == assets::surface_card_axis(cards[1].face));
    CHECK(cards[0].face + 1 == cards[1].face);
    CHECK(cards[0].coverage == doctest::Approx(1.0f));
    CHECK(cards[1].coverage == doctest::Approx(1.0f));
}

TEST_CASE("surface cards: an L shape's cards see what of it lies across each face, and a sliver keeps none")
{
    // Two boxes making an L in the XY plane: [0, 2] x [0, 1] and [0, 1] x [1, 2], one unit tall.
    std::vector<assets::bvh_triangle> triangles;
    add_box(triangles, {0.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 1.0f});
    add_box(triangles, {0.0f, 1.0f, 0.0f}, {1.0f, 2.0f, 1.0f});
    const math::aabb bounds{{0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 1.0f}};
    const std::vector<assets::surface_card> cards = cards_of(triangles, bounds);
    REQUIRE(cards.size() == assets::surface_card_faces);
    // Along X and Y every ray meets one arm or the other; along Z a quarter misses.
    CHECK(card_of(cards, 0)->coverage == doctest::Approx(1.0f));
    CHECK(card_of(cards, 3)->coverage == doctest::Approx(1.0f));
    CHECK(card_of(cards, 4)->coverage == doctest::Approx(0.75f));
    CHECK(card_of(cards, 5)->coverage == doctest::Approx(0.75f));

    // A face that sees less of the mesh than the least coverage keeps no card.
    std::vector<assets::bvh_triangle> sliver;
    add_box(sliver, {0.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 4.0f});
    add_box(sliver, {3.9f, 3.9f, 0.0f}, {4.0f, 4.0f, 0.1f});
    assets::surface_card_options strict;
    strict.min_coverage = 0.2f;
    const std::vector<assets::surface_card> kept = cards_of(sliver, {{0.0f, 0.0f, 0.0f}, {4.0f, 4.0f, 4.0f}}, strict);
    CHECK(card_of(kept, 4) == nullptr);
    CHECK(card_of(kept, 5) == nullptr);
}

TEST_CASE("surface cards: placement does not depend on the order of the triangles, and nothing gives no card")
{
    const assets::mesh_data box = assets::mesh_generators::generate(assets::mesh_generators::box{1.0f, 2.0f, 3.0f});
    assets::mesh_data reversed = box;
    for (std::size_t i = 0; i + 2 < reversed.indices.size(); i += 3)
    {
        std::swap(reversed.indices[i], reversed.indices[i + 2]);
    }
    std::vector<uint32_t> order(reversed.indices.size() / 3);
    for (std::size_t t = 0; t < order.size(); ++t)
    {
        order[t] = static_cast<uint32_t>(order.size() - 1 - t);
    }
    std::vector<uint32_t> shuffled;
    for (const uint32_t t : order)
    {
        shuffled.insert(shuffled.end(), reversed.indices.begin() + t * 3, reversed.indices.begin() + t * 3 + 3);
    }
    reversed.indices = shuffled;
    CHECK(assets::build_mesh_surface_cards(box) == assets::build_mesh_surface_cards(reversed));
    CHECK(assets::build_mesh_surface_cards(assets::mesh_data{}).empty());
}

TEST_CASE("surface cards: a cooked model carries its cards, and a primitive without them reads without")
{
    assets::gltf_document document;
    document.identity = "gltf:cards.glb";
    document.primitives.resize(2);
    assets::gltf_primitive& primitive = document.primitives[0];
    primitive.key = document.identity + "#mesh0/0";
    primitive.geometry = assets::mesh_generators::generate(assets::mesh_generators::box{});
    primitive.geometry.surface_cards = assets::build_mesh_surface_cards(primitive.geometry);
    REQUIRE(primitive.geometry.surface_cards.size() == assets::surface_card_faces);
    assets::gltf_primitive& bare = document.primitives[1];
    bare.key = document.identity + "#mesh1/0";
    bare.geometry = assets::mesh_generators::generate(assets::mesh_generators::box{});

    const std::vector<std::byte> bytes = assets::write_cooked_model(document, {});
    const assets::gltf_document read = assets::read_cooked_model(as_view(bytes), "cards.glb", {});
    REQUIRE(read.primitives.size() == 2);
    CHECK(read.primitives[0].geometry.surface_cards == primitive.geometry.surface_cards);
    CHECK(read.primitives[1].geometry.surface_cards.empty());
    // A loose build of the same geometry places the cards the model carries.
    CHECK(assets::build_mesh_surface_cards(read.primitives[0].geometry) == read.primitives[0].geometry.surface_cards);
}
