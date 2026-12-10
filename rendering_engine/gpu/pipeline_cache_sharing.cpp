// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/pipeline_cache_sharing.hpp>

#include <system_error>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/sha256.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

namespace rendering_engine::gpu
{
    std::string shared_pipeline_cache_key(std::string_view part, std::string_view identity)
    {
        core::sha256 hasher;
        hasher.update(std::string_view{"alphaengine-pipeline-cache-1"});
        hasher.update(std::string_view{"\0", 1});
        hasher.update(part);
        hasher.update(std::string_view{"\0", 1});
        hasher.update(identity);
        return core::sha256::to_hex(hasher.finish());
    }

    std::optional<std::vector<std::byte>> fetch_shared_pipeline_cache(std::string_view key)
    {
        shader_binary_store* const store = shader_binary_store_in_use();
        if (store == nullptr)
        {
            return std::nullopt;
        }
        std::optional<shader_binary_store::found> found = store->get(key);
        if (!found.has_value() || found->bytes.empty())
        {
            return std::nullopt;
        }
        return std::move(found->bytes);
    }

    void share_pipeline_cache(std::string_view key, std::span<const std::byte> bytes)
    {
        if (shader_binary_store* const store = shader_binary_store_in_use(); store != nullptr && !bytes.empty())
        {
            store->put(key, bytes);
        }
    }

    bool fetch_shared_pipeline_cache_file(const std::filesystem::path& file, std::string_view key)
    {
        std::error_code ec;
        if (std::filesystem::exists(file, ec))
        {
            return false;
        }
        const std::optional<std::vector<std::byte>> shared = fetch_shared_pipeline_cache(key);
        if (!shared.has_value())
        {
            return false;
        }
        std::string error;
        if (!core::os::write_file(file, shared->data(), shared->size(), &error))
        {
            LOG_WRN("Pipeline cache: cannot write the shared copy to %s: %s",
                    core::os::path_to_utf8(file).c_str(),
                    error.c_str());
            return false;
        }
        return true;
    }

    void share_pipeline_cache_file(const std::filesystem::path& file, std::string_view key)
    {
        if (shader_binary_store_in_use() == nullptr)
        {
            return;
        }
        std::vector<std::byte> bytes;
        if (core::os::read_file(file, bytes))
        {
            share_pipeline_cache(key, bytes);
        }
    }
} // namespace rendering_engine::gpu
