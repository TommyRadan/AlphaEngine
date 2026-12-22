// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <assets/scene_objects.hpp>
#include <core/guid.hpp>
#include <tests/support/test_support.hpp>

TEST_CASE("scene objects: an object file's header is read whatever its nodes hold")
{
    tests::temporary_directory directory;
    const core::guid id = *core::guid::parse("6ca1602902a7322edb2b85be293ae6a1");
    // Nodes well past what a header takes, which a reader that parsed them would fail on.
    const std::string broken_nodes = R"("nodes": [{"guid": "ffffffffffffffffffffffffffffffff", "order": 9}, )" +
                                     std::string(4096, ' ') + "<<<<<<< ours";
    const std::filesystem::path saved =
        directory.write_file("saved.object.json",
                             R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + id.to_string() +
                                 R"(", "order": 2.5, )" + broken_nodes);
    const std::optional<assets::scene_object_header> header = assets::read_scene_object_header(saved);
    REQUIRE(header.has_value());
    CHECK(header->id == id);
    CHECK(header->order == 2.5);
    CHECK(header->cut_from.is_nil());

    // A file with its nodes first has its header at its end, and one with no order still names its object.
    const std::string filler = R"({"nodes": [{"id": 1, "name": ")" + std::string(4096, 'x') +
                               R"(", "guid": "ffffffffffffffffffffffffffffffff", "order": 9}], )";
    const std::optional<assets::scene_object_header> last = assets::read_scene_object_header(
        directory.write_file("last.object.json", filler + R"("guid": ")" + id.to_string() + R"(", "order": 7})"));
    REQUIRE(last.has_value());
    CHECK(last->id == id);
    CHECK(last->order == 7.0);
    const std::optional<assets::scene_object_header> unordered = assets::read_scene_object_header(
        directory.write_file("unordered.object.json", R"({"guid": ")" + id.to_string() + R"("})"));
    REQUIRE(unordered.has_value());
    CHECK(unordered->id == id);
    CHECK(std::isnan(unordered->order));
}

TEST_CASE("scene objects: a file that gives its object no GUID has no header")
{
    tests::temporary_directory directory;
    const std::string guid = R"("guid": "6ca1602902a7322edb2b85be293ae6a1")";
    CHECK_FALSE(assets::read_scene_object_header(directory.path() / "missing.object.json").has_value());
    // A merge's conflict markers above the GUID.
    CHECK_FALSE(assets::read_scene_object_header(
                    directory.write_file("conflict.object.json", "<<<<<<< ours\n{" + guid + ", \"order\": 1}"))
                    .has_value());
    CHECK_FALSE(
        assets::read_scene_object_header(directory.write_file("nameless.object.json", R"({"order": 1})")).has_value());
    CHECK_FALSE(assets::read_scene_object_header(
                    directory.write_file("malformed.object.json", R"({"guid": "crate", "order": 1})"))
                    .has_value());
    // A node's own GUID is not the object's.
    CHECK_FALSE(assets::read_scene_object_header(
                    directory.write_file("nested.object.json", R"({"order": 1, "nodes": [{)" + guid + "}]}"))
                    .has_value());
}

TEST_CASE("scene objects: of the files that give one object the one named after it is joined")
{
    const std::string farm = "6ca1602902a7322edb2b85be293ae6a1";
    const std::string mill = "00112233445566778899aabbccddeeff";
    const auto file = [](const std::string& name, const std::string& guid, const std::string& node)
    {
        return assets::scene_object_source{name + ".object.json",
                                           R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + guid +
                                               R"(", "order": 1, "nodes": [{"id": 1, "name": ")" + node +
                                               R"(", "parent": null}]})"};
    };
    // The farm has files listed before and after its own, one of them named after another object, and the mill none of
    // its own name, so its first is taken.
    const std::vector<assets::scene_object_source> files{file("0farm", farm, "older farm"),
                                                         file(farm, farm, "farm"),
                                                         file("ffffffffffffffffffffffffffffffff", farm, "other farm"),
                                                         file("mill b", mill, "other mill"),
                                                         file("mill a", mill, "mill")};
    std::vector<std::string> problems;
    std::map<std::string, core::guid> joined;
    const std::optional<std::string> scene =
        assets::join_scene_objects(R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})",
                                   files,
                                   false,
                                   problems,
                                   nullptr,
                                   &joined);
    REQUIRE(scene.has_value());
    CHECK(scene->find("\"farm\"") != std::string::npos);
    CHECK(scene->find("\"mill\"") != std::string::npos);
    CHECK(scene->find("older") == std::string::npos);
    CHECK(scene->find("other") == std::string::npos);
    CHECK(joined == std::map<std::string, core::guid>{{farm + ".object.json", *core::guid::parse(farm)},
                                                      {"mill a.object.json", *core::guid::parse(mill)}});
    for (const std::string name : {"0farm", "ffffffffffffffffffffffffffffffff", "mill b"})
    {
        CHECK(std::count_if(problems.begin(),
                            problems.end(),
                            [&name](const std::string& problem)
                            { return problem.starts_with(name + ".object.json: the object"); }) == 1);
    }
}
