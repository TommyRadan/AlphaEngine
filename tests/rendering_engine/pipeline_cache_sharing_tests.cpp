// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/os/os.hpp>
#include <rendering_engine/gpu/pipeline_cache_sharing.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    struct memory_store final : gpu::shader_binary_store
    {
        std::map<std::string, std::vector<std::byte>, std::less<>> entries;

        // Taken out with the case that installed it, also when a check ends the case.
        ~memory_store() override
        {
            gpu::set_shader_binary_store(nullptr);
        }

        std::optional<found> get(std::string_view key) override
        {
            const auto it = entries.find(key);
            return it == entries.end() ? std::nullopt : std::optional<found>{found{it->second, true}};
        }

        void put(std::string_view key, std::span<const std::byte> bytes) override
        {
            entries[std::string{key}] = {bytes.begin(), bytes.end()};
        }
    };

    std::vector<std::byte> bytes_of(std::string_view text)
    {
        const auto* const data = reinterpret_cast<const std::byte*>(text.data());
        return {data, data + text.size()};
    }
} // namespace

TEST_CASE("pipeline cache sharing: a cache is keyed by its part and the GPU's identity")
{
    const std::string key = gpu::shared_pipeline_cache_key("vulkan", "vulkan:1:2:3:00");
    CHECK(key.size() == 64);
    CHECK(key.find_first_not_of("0123456789abcdef") == std::string::npos);
    CHECK(key == gpu::shared_pipeline_cache_key("vulkan", "vulkan:1:2:3:00"));
    CHECK(key != gpu::shared_pipeline_cache_key("vulkan", "vulkan:1:2:4:00"));
    CHECK(gpu::shared_pipeline_cache_key("d3d12-library", "x") != gpu::shared_pipeline_cache_key("d3d12-index", "x"));
}

TEST_CASE("pipeline cache sharing: a file is fetched where it is missing and shared from where it is")
{
    const tests::temporary_directory directory;
    const std::filesystem::path file = directory.path() / "pipelines.bin";
    const std::string key = gpu::shared_pipeline_cache_key("test", "gpu");

    // Without a store nothing is fetched or shared.
    CHECK_FALSE(gpu::fetch_shared_pipeline_cache(key).has_value());
    CHECK_FALSE(gpu::fetch_shared_pipeline_cache_file(file, key));

    memory_store store;
    gpu::set_shader_binary_store(&store);
    CHECK_FALSE(gpu::fetch_shared_pipeline_cache_file(file, key));
    store.entries[key] = bytes_of("shared pipelines");
    CHECK(gpu::fetch_shared_pipeline_cache_file(file, key));
    CHECK(tests::read_file(file) == "shared pipelines");

    // A file this machine has stays as it is.
    REQUIRE(core::os::write_file(file, "own pipelines", 13));
    CHECK_FALSE(gpu::fetch_shared_pipeline_cache_file(file, key));
    CHECK(tests::read_file(file) == "own pipelines");

    // Sharing puts the file's bytes under the key.
    gpu::share_pipeline_cache_file(file, key);
    CHECK(store.entries[key] == bytes_of("own pipelines"));
}
