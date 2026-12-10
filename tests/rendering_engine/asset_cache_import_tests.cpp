// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>

#include <assets/asset_database.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/gltf_importer.hpp>
#include <core/log.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // Every field of two imports' primitives a draw reads.
    void check_same_geometry(const assets::gltf_document& a, const assets::gltf_document& b)
    {
        REQUIRE(a.primitives.size() == b.primitives.size());
        for (std::size_t i = 0; i < a.primitives.size(); ++i)
        {
            CAPTURE(i);
            const assets::mesh_data& x = a.primitives[i].geometry;
            const assets::mesh_data& y = b.primitives[i].geometry;
            CHECK(a.primitives[i].key == b.primitives[i].key);
            CHECK(x.vertex_bytes == y.vertex_bytes);
            CHECK(x.indices == y.indices);
            CHECK(x.lightmap_uvs.size() == y.lightmap_uvs.size());
            CHECK(x.clusters.size() == y.clusters.size());
            CHECK(x.cluster_hierarchy.size() == y.cluster_hierarchy.size());
        }
    }
} // namespace

TEST_CASE("asset cache: a loose model's second import comes from the derived data cache with the same geometry")
{
    REQUIRE(core::default_vfs().mount_count() == 0);
    tests::temporary_directory directory;
    std::filesystem::copy(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests/fixtures/cook_determinism/content",
                          directory.path() / "content",
                          std::filesystem::copy_options::recursive);
    core::default_vfs().mount_directory(directory.path() / "content");
    assets::asset_database database{directory.path() / "content", false};
    assets::derived_data_cache cache{directory.path() / "ddc"};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        database.scan();
        // The dense model cuts into clusters with a hierarchy; the crate's meta asks for lightmap UVs.
        for (const char* model : {"models/dense.gltf", "models/crate.gltf"})
        {
            CAPTURE(model);
            const assets::gltf_document plain = rendering_engine::import_loose_gltf(model, &database, nullptr);
            const assets::gltf_document first = rendering_engine::import_loose_gltf(model, &database, &cache);
            const assets::gltf_document second = rendering_engine::import_loose_gltf(model, &database, &cache);
            check_same_geometry(plain, first);
            check_same_geometry(plain, second);
        }
    }
    CHECK(cache.misses() == 2);
    CHECK(cache.hits() == 2);
    core::default_vfs().unmount_all();
}
