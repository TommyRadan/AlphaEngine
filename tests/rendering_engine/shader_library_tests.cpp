// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace shader_library = rendering_engine::gpu::shader_library;
    using shader_library::shader_origin;

    // A content root mounted as the VFS root for the test's length. The
    // library's text for every path the test names is dropped on both ends,
    // so no case sees another's files.
    struct content_fixture
    {
        explicit content_fixture(std::vector<std::string> paths) : touched(std::move(paths))
        {
            REQUIRE(core::default_vfs().mount_count() == 0);
            core::default_vfs().mount_directory(directory.path());
            forget();
        }

        ~content_fixture()
        {
            core::default_vfs().unmount_all();
            forget();
        }

        content_fixture(const content_fixture&) = delete;
        content_fixture& operator=(const content_fixture&) = delete;

        std::filesystem::path write_shader(std::string_view path, std::string_view text) const
        {
            return directory.write_file(std::string{shader_library::asset_directory} + std::string{path}, text);
        }

        void forget() const
        {
            for (const std::string& path : touched)
            {
                shader_library::refresh(path);
            }
            (void)shader_library::changed_asset_paths();
        }

        tests::temporary_directory directory;
        std::vector<std::string> touched;
    };

    bool contains_path(const std::vector<std::string>& paths, std::string_view path)
    {
        return std::find(paths.begin(), paths.end(), path) != paths.end();
    }

    // Moves a file's modification time well past the file system's
    // timestamp granularity, so an edit is seen as one.
    void touch_later(const std::filesystem::path& file)
    {
        std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds{5});
    }
} // namespace

TEST_CASE("shader library: an asset shader under the content's shaders directory resolves in every build")
{
    const content_fixture content{{"game/rim.frag.glsl"}};
    CHECK_FALSE(shader_library::contains("game/rim.frag.glsl"));

    content.write_shader("game/rim.frag.glsl", "// rim\n");
    shader_library::refresh("game/rim.frag.glsl");
    CHECK(shader_library::origin("game/rim.frag.glsl") == shader_origin::asset);
    CHECK(shader_library::source("game/rim.frag.glsl") == "// rim\n");
}

TEST_CASE("shader library: an asset shader takes precedence over the engine's copy of the same path")
{
    const content_fixture content{{"include/constants.glsl"}};
    REQUIRE(shader_library::origin("include/constants.glsl") != shader_origin::asset);
    const std::string engine_copy{shader_library::source("include/constants.glsl")};

    content.write_shader("include/constants.glsl", "// replaced\n");
    shader_library::refresh("include/constants.glsl");
    CHECK(shader_library::origin("include/constants.glsl") == shader_origin::asset);
    CHECK(shader_library::source("include/constants.glsl") == "// replaced\n");

    core::default_vfs().unmount_all();
    shader_library::refresh("include/constants.glsl");
    CHECK(shader_library::source("include/constants.glsl") == engine_copy);
}

TEST_CASE("shader library: the generated bindings header always comes from the embedded registry")
{
    const content_fixture content{{"include/bindings.glsl"}};
    content.write_shader("include/bindings.glsl", "// not the binding table\n");
    shader_library::refresh("include/bindings.glsl");
    CHECK(shader_library::origin("include/bindings.glsl") == shader_origin::embedded);
    CHECK(shader_library::source("include/bindings.glsl") != "// not the binding table\n");
}

TEST_CASE("shader library: a shaders directory that no mount holds is not read")
{
    const tests::temporary_directory directory;
    directory.write_file("shaders/game/stray.vert.glsl", "// stray\n");
    REQUIRE(core::default_vfs().mount_count() == 0);
    const std::filesystem::path previous = std::filesystem::current_path();
    std::filesystem::current_path(directory.path());
    const bool found = shader_library::contains("game/stray.vert.glsl");
    std::filesystem::current_path(previous);
    CHECK_FALSE(found);
}

TEST_CASE("shader library: changed asset paths reports an edit, an addition and a removal once each")
{
    const content_fixture content{{"game/water.frag.glsl", "include/fog.glsl"}};
    const std::filesystem::path water = content.write_shader("game/water.frag.glsl", "// calm\n");
    REQUIRE(shader_library::source("game/water.frag.glsl") == "// calm\n");
    REQUIRE(shader_library::origin("include/fog.glsl") != shader_origin::asset);
    // The water shader appeared after an earlier lookup found none, which
    // counts as a change; once reported, nothing is left to report.
    (void)shader_library::changed_asset_paths();
    CHECK(shader_library::changed_asset_paths().empty());

    SUBCASE("an edit")
    {
        content.write_shader("game/water.frag.glsl", "// stormy\n");
        touch_later(water);
        const std::vector<std::string> changed = shader_library::changed_asset_paths();
        CHECK(changed == std::vector<std::string>{"game/water.frag.glsl"});
        CHECK(shader_library::source("game/water.frag.glsl") == "// calm\n");
        shader_library::refresh("game/water.frag.glsl");
        CHECK(shader_library::source("game/water.frag.glsl") == "// stormy\n");
        CHECK(shader_library::changed_asset_paths().empty());
    }

    SUBCASE("an asset added over an engine shader")
    {
        content.write_shader("include/fog.glsl", "// no fog\n");
        CHECK(contains_path(shader_library::changed_asset_paths(), "include/fog.glsl"));
        shader_library::refresh("include/fog.glsl");
        CHECK(shader_library::origin("include/fog.glsl") == shader_origin::asset);
    }

    SUBCASE("a removal")
    {
        std::filesystem::remove(water);
        CHECK(shader_library::changed_asset_paths() == std::vector<std::string>{"game/water.frag.glsl"});
        shader_library::refresh("game/water.frag.glsl");
        CHECK_FALSE(shader_library::contains("game/water.frag.glsl"));
    }
}

TEST_CASE("shader library: an asset shader compiles against the engine's shader headers")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const content_fixture content{{"game/tint.frag.glsl"}};
    content.write_shader("game/tint.frag.glsl",
                         "#version 450\n"
                         "#include \"include/per_frame.glsl\"\n"
                         "layout(location = 0) out vec4 out_color;\n"
                         "void main()\n"
                         "{\n"
                         "    out_color = vec4(fract(u_frame.time.x), 0.0, 0.0, 1.0);\n"
                         "}\n");
    const std::vector<uint32_t> spirv = rendering_engine::gpu::compile_library_shader(
        "game/tint.frag.glsl", rendering_engine::gpu::shader_stage::fragment);
    CHECK_FALSE(spirv.empty());
}
