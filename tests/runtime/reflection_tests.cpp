// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/math/vec3.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_serializer.hpp>

// The registry's field model: fields held as a shared resource, handle fields and lists of points, and how a
// scene file carries them.

namespace
{
    // A resource a field holds by shared pointer, named in files by its text.
    struct shared_resource
    {
        std::string key;
    };

    // How many resources resolve_resource made: a clone must make none.
    int g_resolved = 0;

    std::optional<std::shared_ptr<shared_resource>> resolve_resource(const std::string& key)
    {
        if (key == "missing")
        {
            return std::nullopt;
        }
        ++g_resolved;
        return key.empty() ? nullptr : std::make_shared<shared_resource>(shared_resource{key});
    }

    // A component with a field held as a shared resource, a handle field, a list of points, and a field set
    // through accessors that runs only while a flag is up.
    struct resource_component
    {
        std::shared_ptr<shared_resource> resource;
        std::shared_ptr<const int> opaque;
        std::vector<core::math::vec3> points;
        bool has_extra{false};
        float extra{0.0f};
        bool copyable{true};
    };

    struct scene_fixture
    {
        scene_fixture()
        {
            scene.init();
        }

        ~scene_fixture()
        {
            scene.quit();
        }

        scene_fixture(const scene_fixture&) = delete;
        scene_fixture& operator=(const scene_fixture&) = delete;

        runtime::scene scene;
    };

    // The component entries @p target saves as.
    nlohmann::json saved_components(runtime::node& target)
    {
        const nlohmann::json document = nlohmann::json::parse(runtime::save_subtree(target).to_string());
        return document["nodes"][0]["components"];
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_component<resource_component>("test_resource")
        .field(
            "resource",
            [](const resource_component& c) { return c.resource; },
            [](resource_component& c, std::shared_ptr<shared_resource> value) { c.resource = std::move(value); },
            [](const std::shared_ptr<shared_resource>& value) { return value != nullptr ? value->key : std::string{}; },
            resolve_resource)
        .asset("resource")
        .handle(
            "opaque",
            [](const resource_component& c) { return c.opaque; },
            [](resource_component& c, std::shared_ptr<const int> value) { c.opaque = std::move(value); })
        .field("points", &resource_component::points)
        .field("has_extra", &resource_component::has_extra)
        .field(
            "extra",
            [](const resource_component& c) { return c.extra; },
            [](resource_component& c, float value) { c.extra = value; })
        .when([](const resource_component& c) { return c.has_extra; })
        .uncopyable_reason([](const resource_component& c) -> std::string
                           { return c.copyable ? "" : "the test says it cannot be copied"; });
}

TEST_CASE("reflection: a handle field is neither saved nor loaded, and a resource field resolves on load")
{
    scene_fixture fixture;
    runtime::node& source = fixture.scene.create_node(core::string_id{"source"});
    resource_component original;
    original.resource = std::make_shared<shared_resource>(shared_resource{"stone"});
    original.opaque = std::make_shared<const int>(7);
    original.points = {{1.0f, 2.0f, 3.0f}};
    source.add_component(original);

    const nlohmann::json entries = saved_components(source);
    REQUIRE(entries.size() == 1);
    const nlohmann::json& fields = entries[0]["fields"];
    CHECK(fields["resource"] == "stone");
    CHECK_FALSE(fields.contains("opaque"));
    CHECK_FALSE(fields.contains("extra"));
    CHECK(fields["points"] == nlohmann::json::parse("[[1, 2, 3]]"));

    g_resolved = 0;
    const auto parsed = runtime::scene_document::parse(runtime::save_subtree(source).to_string());
    REQUIRE(parsed.has_value());
    const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, fixture.scene.root);
    REQUIRE(loaded.size() == 1);
    const resource_component* restored = loaded.front()->get_component<resource_component>();
    REQUIRE(restored != nullptr);
    REQUIRE(restored->resource != nullptr);
    CHECK(restored->resource != original.resource);
    CHECK(restored->resource->key == "stone");
    CHECK(restored->opaque == nullptr);
    CHECK(restored->points == original.points);
    CHECK(g_resolved == 1);
}
