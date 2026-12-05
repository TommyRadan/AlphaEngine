// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <assets/hlod_build.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/placeholder_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

// The cook reads a cell's scene file without the runtime (assets/hlod_build.hpp). These hold that reader to what
// the runtime writes: a scene of runtime nodes, with their hierarchy, transforms and active flags, saved by
// runtime::save_scene, gives the cook the world matrices the runtime draws its meshes at and the bounds of the
// vertices it places, so a change to how a save writes nodes fails here. The mesh component entries themselves are
// written by hand (a mesh component needs a GPU device), parked on the nodes as a load without a renderer parks
// them, so the mesh component's own fields are held to the format by the scene serializer's tests instead.

namespace
{
    std::string sphere_key(unsigned int stacks)
    {
        return assets::mesh_generators::cache_key(assets::mesh_generators::sphere{.stacks = stacks, .slices = 16});
    }

    // A mesh component entry as a scene file holds it, parked on the node as a load without a renderer parks it.
    void add_mesh_entry(runtime::node& node, const std::string& reference)
    {
        runtime::placeholder_component parked;
        parked.entries.push_back({0,
                                  R"({"type":"mesh","fields":{"mesh":")" + reference +
                                      R"(","material":{"type":"standard","fields":{"base_color":[0.5,0.5,0.5,1]}}}})"});
        node.add_component(std::move(parked));
    }

    const assets::mesh_data* generate(const std::string& reference, const std::string& /*guid*/)
    {
        static std::map<std::string, std::optional<assets::mesh_data>> generated;
        auto [entry, inserted] = generated.try_emplace(reference);
        if (inserted)
        {
            entry->second = assets::mesh_generators::generate_from_cache_key(reference);
        }
        return entry->second ? &*entry->second : nullptr;
    }
} // namespace

TEST_CASE("hlod scene: the cook's reader finds in a saved scene the meshes and world matrices the runtime draws")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    // A turned, scaled group with a mesh under it; a mesh with a scale of its own; a mesh under an inactive node.
    runtime::node& group = scene.create_node(core::string_id{"group"});
    group.transform.set_position(core::math::vec3{10.0f, 0.0f, 0.0f});
    group.transform.set_quaternion(core::math::quat{0.70710678f, 0.0f, 0.0f, 0.70710678f});
    group.transform.set_scale(core::math::vec3{2.0f, 2.0f, 2.0f});
    runtime::node& a = scene.create_node(core::string_id{"a"}, &group);
    a.transform.set_position(core::math::vec3{1.0f, 0.0f, 0.5f});
    add_mesh_entry(a, sphere_key(8));
    runtime::node& b = scene.create_node(core::string_id{"b"});
    b.transform.set_position(core::math::vec3{0.0f, 5.0f, 0.0f});
    b.transform.set_scale(core::math::vec3{1.0f, 3.0f, 1.0f});
    add_mesh_entry(b, sphere_key(10));
    runtime::node& off = scene.create_node(core::string_id{"off"});
    off.set_active(false);
    runtime::node& hidden = scene.create_node(core::string_id{"hidden"}, &off);
    add_mesh_entry(hidden, sphere_key(12));
    scenes.apply_deferred();
    scene.propagate_transforms();

    const std::string text = runtime::save_scene(scene).to_string();
    std::string error;
    const std::optional<std::vector<assets::hlod_mesh>> meshes = assets::collect_hlod_meshes(text, &error);
    REQUIRE_MESSAGE(meshes.has_value(), error);
    REQUIRE(meshes->size() == 2);
    for (const assets::hlod_mesh& mesh : *meshes)
    {
        CAPTURE(mesh.reference);
        const runtime::node* drawn = mesh.reference == sphere_key(8) ? &a : &b;
        CHECK(mesh.reference != sphere_key(12));
        const core::math::mat4 expected = drawn->world_matrix();
        for (int index = 0; index < 16; ++index)
        {
            CAPTURE(index);
            CHECK(mesh.world.m[index] == doctest::Approx(expected.m[index]).epsilon(1e-4));
        }
        CHECK(mesh.base_color.x == doctest::Approx(0.5f));
    }

    // Unsimplified, the HLOD covers exactly the vertices the runtime places.
    float lowest[3] = {
        std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    float highest[3] = {std::numeric_limits<float>::lowest(),
                        std::numeric_limits<float>::lowest(),
                        std::numeric_limits<float>::lowest()};
    for (const auto& [node, key] : {std::pair{&a, sphere_key(8)}, std::pair{&b, sphere_key(10)}})
    {
        const assets::mesh_data& mesh = *generate(key, {});
        const core::math::mat4 placed = node->world_matrix();
        for (std::size_t offset = 0; offset + mesh.vertex_stride <= mesh.vertex_bytes.size();
             offset += mesh.vertex_stride)
        {
            float position[3];
            std::memcpy(position, mesh.vertex_bytes.data() + offset, sizeof(position));
            const core::math::vec4 world_position =
                placed * core::math::vec4{position[0], position[1], position[2], 1.0f};
            const float coordinates[3] = {world_position.x, world_position.y, world_position.z};
            for (int axis = 0; axis < 3; ++axis)
            {
                lowest[axis] = std::min(lowest[axis], coordinates[axis]);
                highest[axis] = std::max(highest[axis], coordinates[axis]);
            }
        }
    }
    const std::optional<assets::cell_hlod> hlod =
        assets::build_cell_hlod(text, generate, {}, assets::hlod_options{.reduction = 1.0f, .max_error = 0.0f});
    REQUIRE(hlod.has_value());
    REQUIRE(hlod->mesh.bounds.has_value());
    CHECK(hlod->mesh.bounds->min.x == doctest::Approx(lowest[0]).epsilon(1e-4));
    CHECK(hlod->mesh.bounds->min.y == doctest::Approx(lowest[1]).epsilon(1e-4));
    CHECK(hlod->mesh.bounds->min.z == doctest::Approx(lowest[2]).epsilon(1e-4));
    CHECK(hlod->mesh.bounds->max.x == doctest::Approx(highest[0]).epsilon(1e-4));
    CHECK(hlod->mesh.bounds->max.y == doctest::Approx(highest[1]).epsilon(1e-4));
    CHECK(hlod->mesh.bounds->max.z == doctest::Approx(highest[2]).epsilon(1e-4));
}
