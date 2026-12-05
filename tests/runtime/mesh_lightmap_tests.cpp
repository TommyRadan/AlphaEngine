// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <assets/half_float_texture.hpp>
#include <assets/lightmap.hpp>
#include <core/log.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <runtime/components/mesh_component.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A lightmap @p size texels across with its full chain, every texel a
    // dim grey.
    assets::lightmap grey_lightmap(std::uint32_t size)
    {
        assets::lightmap lightmap;
        for (;;)
        {
            assets::half_float_level level;
            level.size = size;
            level.texels.assign(static_cast<std::size_t>(size) * size * 4, static_cast<std::uint16_t>(0x3400u));
            lightmap.levels.push_back(std::move(level));
            if (size == 1)
            {
                break;
            }
            size /= 2;
        }
        return lightmap;
    }

    std::string write_lightmap(tests::temporary_directory& directory, const std::string& name, std::uint32_t size)
    {
        const std::vector<std::byte> bytes = assets::encode_half_float_texture(grey_lightmap(size));
        const std::filesystem::path file = directory.path() / name;
        REQUIRE(core::os::write_file(file, bytes.data(), bytes.size()));
        return core::os::path_to_utf8(file);
    }
} // namespace

TEST_CASE("mesh lightmap: a lightmap loads once and is shared while it is held")
{
    tests::temporary_directory directory;
    const std::string path = write_lightmap(directory, "room.lightmap.ktx2", 8);

    const std::shared_ptr<const runtime::lightmap_asset> first = runtime::load_lightmap(path, nullptr);
    REQUIRE(first != nullptr);
    CHECK(first->path == path);
    CHECK(first->lightmap.resolution() == 8);
    CHECK(first->lightmap.levels.size() == 4);
    CHECK(runtime::load_lightmap(path, nullptr) == first);

    const std::string other = write_lightmap(directory, "hall.lightmap.ktx2", 4);
    const std::shared_ptr<const runtime::lightmap_asset> second = runtime::load_lightmap(other, nullptr);
    REQUIRE(second != nullptr);
    CHECK(second != first);

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(runtime::load_lightmap(core::os::path_to_utf8(directory.path() / "none.lightmap.ktx2"), nullptr) == nullptr);
    directory.write_file("broken.lightmap.ktx2", "not a lightmap");
    CHECK(runtime::load_lightmap(core::os::path_to_utf8(directory.path() / "broken.lightmap.ktx2"), nullptr) ==
          nullptr);
}

TEST_CASE("mesh lightmap: a mesh component holds its lightmap and where its UVs lie in it")
{
    tests::temporary_directory directory;
    const std::string path = write_lightmap(directory, "room.lightmap.ktx2", 4);
    runtime::mesh_component mesh;
    CHECK(mesh.lightmap() == nullptr);
    const core::math::vec4 identity = mesh.lightmap_scale_offset();
    CHECK(identity.x == 1.0f);
    CHECK(identity.y == 1.0f);
    CHECK(identity.z == 0.0f);
    CHECK(identity.w == 0.0f);

    mesh.set_lightmap(runtime::load_lightmap(path, nullptr));
    mesh.set_lightmap_scale_offset(core::math::vec4{0.5f, 0.25f, 0.5f, 0.0f});
    REQUIRE(mesh.lightmap() != nullptr);
    CHECK(mesh.lightmap()->path == path);
    CHECK(mesh.lightmap_scale_offset().y == 0.25f);
    CHECK(mesh.lightmap_scale_offset().z == 0.5f);

    mesh.set_lightmap(nullptr);
    CHECK(mesh.lightmap() == nullptr);
}
