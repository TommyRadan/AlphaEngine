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
    const content_fixture content{{"game/rim.hlsl"}};
    CHECK_FALSE(shader_library::contains("game/rim.hlsl"));

    content.write_shader("game/rim.hlsl", "// rim\n");
    shader_library::refresh("game/rim.hlsl");
    CHECK(shader_library::origin("game/rim.hlsl") == shader_origin::asset);
    CHECK(shader_library::source("game/rim.hlsl") == "// rim\n");
}

TEST_CASE("shader library: an asset shader takes precedence over the engine's copy of the same path")
{
    const content_fixture content{{"include/constants.hlsli"}};
    REQUIRE(shader_library::origin("include/constants.hlsli") != shader_origin::asset);
    const std::string engine_copy{shader_library::source("include/constants.hlsli")};

    content.write_shader("include/constants.hlsli", "// replaced\n");
    shader_library::refresh("include/constants.hlsli");
    CHECK(shader_library::origin("include/constants.hlsli") == shader_origin::asset);
    CHECK(shader_library::source("include/constants.hlsli") == "// replaced\n");

    core::default_vfs().unmount_all();
    shader_library::refresh("include/constants.hlsli");
    CHECK(shader_library::source("include/constants.hlsli") == engine_copy);
}

TEST_CASE("shader library: the generated bindings header always comes from the embedded registry")
{
    const content_fixture content{{"include/bindings.hlsli"}};
    content.write_shader("include/bindings.hlsli", "// not the binding table\n");
    shader_library::refresh("include/bindings.hlsli");
    CHECK(shader_library::origin("include/bindings.hlsli") == shader_origin::embedded);
    CHECK(shader_library::source("include/bindings.hlsli") != "// not the binding table\n");
}

#if defined(ALPHAENGINE_TOOLS)
TEST_CASE("shader library: a shader checked out with CRLF line endings reads as its embedded copy")
{
    // A copy: the root the accessor refers to changes on the next line.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
    const std::filesystem::path previous = shader_library::override_root();
    shader_library::set_override_root({});
    const std::string embedded{shader_library::source("include/constants.hlsli")};
    REQUIRE(shader_library::origin("include/constants.hlsli") == shader_origin::embedded);
    REQUIRE(embedded.find('\n') != std::string::npos);

    std::string checked_out;
    for (const char c : embedded)
    {
        checked_out += c == '\n' ? std::string{"\r\n"} : std::string{c};
    }
    const tests::temporary_directory directory;
    directory.write_file("include/constants.hlsli", checked_out);
    shader_library::set_override_root(directory.path());
    CHECK(shader_library::origin("include/constants.hlsli") == shader_origin::override_file);
    CHECK(shader_library::source("include/constants.hlsli") == embedded);
    shader_library::set_override_root(previous);
}
#endif

TEST_CASE("shader library: a shaders directory that no mount holds is not read")
{
    const tests::temporary_directory directory;
    directory.write_file("shaders/game/stray.hlsl", "// stray\n");
    REQUIRE(core::default_vfs().mount_count() == 0);
    const std::filesystem::path previous = std::filesystem::current_path();
    std::filesystem::current_path(directory.path());
    const bool found = shader_library::contains("game/stray.hlsl");
    std::filesystem::current_path(previous);
    CHECK_FALSE(found);
}

TEST_CASE("shader library: changed asset paths reports an edit, an addition and a removal once each")
{
    const content_fixture content{{"game/water.hlsl", "include/fog.hlsli"}};
    const std::filesystem::path water = content.write_shader("game/water.hlsl", "// calm\n");
    REQUIRE(shader_library::source("game/water.hlsl") == "// calm\n");
    REQUIRE(shader_library::origin("include/fog.hlsli") != shader_origin::asset);
    // The water shader appeared after an earlier lookup found none, which
    // counts as a change; once reported, nothing is left to report.
    (void)shader_library::changed_asset_paths();
    CHECK(shader_library::changed_asset_paths().empty());

    SUBCASE("an edit")
    {
        content.write_shader("game/water.hlsl", "// stormy\n");
        touch_later(water);
        const std::vector<std::string> changed = shader_library::changed_asset_paths();
        CHECK(changed == std::vector<std::string>{"game/water.hlsl"});
        CHECK(shader_library::source("game/water.hlsl") == "// calm\n");
        shader_library::refresh("game/water.hlsl");
        CHECK(shader_library::source("game/water.hlsl") == "// stormy\n");
        CHECK(shader_library::changed_asset_paths().empty());
    }

    SUBCASE("an asset added over an engine shader")
    {
        content.write_shader("include/fog.hlsli", "// no fog\n");
        CHECK(contains_path(shader_library::changed_asset_paths(), "include/fog.hlsli"));
        shader_library::refresh("include/fog.hlsli");
        CHECK(shader_library::origin("include/fog.hlsli") == shader_origin::asset);
    }

    SUBCASE("a removal")
    {
        std::filesystem::remove(water);
        CHECK(shader_library::changed_asset_paths() == std::vector<std::string>{"game/water.hlsl"});
        shader_library::refresh("game/water.hlsl");
        CHECK_FALSE(shader_library::contains("game/water.hlsl"));
    }
}

TEST_CASE("shader library: an asset shader compiles against the engine's shader headers" *
          doctest::skip(!rendering_engine::gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const content_fixture content{{"game/tint.hlsl"}};
    content.write_shader("game/tint.hlsl",
                         "#include \"include/per_frame.hlsli\"\n"
                         "float4 ps_main() : SV_Target0\n"
                         "{\n"
                         "    return float4(frac(u_frame.time.x), 0.0, 0.0, 1.0);\n"
                         "}\n");
    const std::vector<uint32_t> spirv =
        rendering_engine::gpu::compile_library_shader("game/tint.hlsl", rendering_engine::gpu::shader_stage::fragment);
    CHECK_FALSE(spirv.empty());
}
