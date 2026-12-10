// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/content_chunks.hpp>

#include <memory>
#include <system_error>
#include <utility>

#include <assets/asset_database.hpp>
#include <assets/content_chunks.hpp>
#include <assets/content_patches.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/vfs.hpp>

namespace runtime
{
    namespace
    {
        void fail(std::string* error, std::string reason)
        {
            LOG_WRN("content: %s", reason.c_str());
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
        }

        // The version content_version() reports: the engine's base content's, as patch_base last left it.
        std::string& reported_version()
        {
            static std::string version;
            return version;
        }
    } // namespace

    std::string content_version()
    {
        return reported_version();
    }

    content_chunks::content_chunks() = default;
    content_chunks::~content_chunks() = default;

    std::optional<std::filesystem::path> content_chunks::mount_patches(const std::filesystem::path& root,
                                                                       std::string_view chunk,
                                                                       std::string version,
                                                                       core::vfs& files,
                                                                       std::string* reached)
    {
        const assets::content_patch_chain chain = assets::chain_content_patches(root, chunk, std::move(version));
        for (const auto& [archive, reason] : chain.refused)
        {
            LOG_WRN(
                "content: the patch %s is not mounted: %s", core::os::path_to_utf8(archive).c_str(), reason.c_str());
        }
        std::optional<std::filesystem::path> top;
        for (const assets::content_patch& patch : chain.applied)
        {
            auto mount = std::make_unique<core::archive_mount>(patch.archive);
            if (!mount->valid())
            {
                LOG_WRN("content: the patch %s does not read; the patches after it are not mounted",
                        core::os::path_to_utf8(patch.archive).c_str());
                break;
            }
            files.mount(std::move(mount));
            LOG_INF("content: patched the chunk '%.*s' from %s to %s (%s)",
                    static_cast<int>(chunk.size()),
                    chunk.data(),
                    patch.info.base_version.c_str(),
                    patch.info.content_version.c_str(),
                    core::os::path_to_utf8(patch.archive.filename()).c_str());
            top = patch.archive;
            if (reached != nullptr)
            {
                *reached = patch.info.content_version;
            }
        }
        return top;
    }

    const std::string& content_chunks::patch_base(const std::filesystem::path& content_root,
                                                  std::string version,
                                                  bool loose,
                                                  core::vfs& files)
    {
        m_top_base_patch.reset();
        m_version =
            loose ? std::move(version) : assets::manifest_content_version(content_root).value_or(std::move(version));
        m_unpatched_version = m_version;
        if (!loose)
        {
            m_top_base_patch = mount_patches(content_root, assets::base_chunk, m_version, files, &m_version);
        }
        reported_version() = m_version;
        LOG_INF("content: version %s", m_version.empty() ? "(none)" : m_version.c_str());
        return m_version;
    }

    void content_chunks::configure(const std::vector<assets::content_chunk>& chunks,
                                   std::filesystem::path content_root,
                                   bool loose,
                                   core::vfs* files,
                                   assets::asset_database* database,
                                   core::event_bus* events)
    {
        m_content_root = std::move(content_root);
        m_loose = loose;
        m_files = files;
        m_database = database;
        m_events = events;
        m_chunks.clear();
        for (const assets::content_chunk& chunk : chunks)
        {
            chunk_state state;
            state.name = chunk.name;
            state.required = chunk.required;
            state.ships = chunk.ships;
            state.installed = loose;
            state.mounted = loose;
            m_chunks.push_back(std::move(state));
        }
        refresh_installed();
    }

    void content_chunks::refresh_installed() const
    {
        for (chunk_state& chunk : m_chunks)
        {
            if (!chunk.mounted)
            {
                std::error_code ec;
                chunk.installed = std::filesystem::exists(assets::chunk_root(m_content_root, chunk.name), ec);
            }
        }
    }

    const std::vector<chunk_state>& content_chunks::chunks() const
    {
        refresh_installed();
        return m_chunks;
    }

    void content_chunks::mount_installed()
    {
        refresh_installed();
        for (const chunk_state& chunk : m_chunks)
        {
            if (chunk.installed && !chunk.mounted && is_owned(chunk.name))
            {
                std::string error;
                if (!mount(chunk.name, &error))
                {
                    LOG_WRN("content: the installed chunk '%s' is not mounted: %s", chunk.name.c_str(), error.c_str());
                }
            }
        }
    }

    void content_chunks::set_entitlements(const content_entitlements* entitlements) noexcept
    {
        m_entitlements = entitlements;
    }

    const chunk_state* content_chunks::find(std::string_view name) const noexcept
    {
        for (const chunk_state& chunk : m_chunks)
        {
            if (chunk.name == name)
            {
                return &chunk;
            }
        }
        return nullptr;
    }

    chunk_state* content_chunks::find_mutable(std::string_view name) noexcept
    {
        return const_cast<chunk_state*>(find(name));
    }

    bool content_chunks::is_installed(std::string_view name) const
    {
        refresh_installed();
        const chunk_state* chunk = find(name);
        return chunk != nullptr && chunk->installed;
    }

    bool content_chunks::is_owned(std::string_view name) const
    {
        return find(name) != nullptr && (m_entitlements == nullptr || m_entitlements->owns(name));
    }

    bool content_chunks::is_mounted(std::string_view name) const noexcept
    {
        const chunk_state* chunk = find(name);
        return chunk != nullptr && chunk->mounted;
    }

    bool content_chunks::mount(std::string_view name, std::string* error)
    {
        chunk_state* chunk = find_mutable(name);
        const std::string label{name};
        if (chunk == nullptr)
        {
            fail(error, "the project has no chunk '" + label + "'");
            return false;
        }
        if (chunk->mounted)
        {
            return true;
        }
        refresh_installed();
        if (!chunk->installed)
        {
            fail(error, "the chunk '" + label + "' is not installed");
            return false;
        }
        if (!is_owned(name))
        {
            fail(error, "the chunk '" + label + "' is not owned");
            return false;
        }
        for (const std::string& required : chunk->required)
        {
            if (required != assets::base_chunk && !is_mounted(required))
            {
                std::string reason = "the chunk '" + label + "' requires '";
                reason += required;
                reason += "', which is not mounted";
                fail(error, std::move(reason));
                return false;
            }
        }
        const std::filesystem::path root = assets::chunk_root(m_content_root, name);
        if (m_files != nullptr)
        {
            std::error_code ec;
            if (std::filesystem::is_regular_file(root, ec))
            {
                auto archive = std::make_unique<core::archive_mount>(root);
                if (!archive->valid())
                {
                    fail(error, "the chunk '" + label + "' is no archive: " + core::os::path_to_utf8(root));
                    return false;
                }
                m_files->mount(std::move(archive));
            }
            else
            {
                m_files->mount_directory(root, {}, false);
            }
            // The chunk's patches above it, from the version its manifest names, else the base's as released.
            const std::optional<std::filesystem::path> top = mount_patches(
                root, name, assets::manifest_content_version(root).value_or(m_unpatched_version), *m_files, nullptr);
            if (top.has_value() && m_database != nullptr)
            {
                m_database->set_manifest_source(root, *top);
            }
        }
        if (m_database != nullptr && m_database->cooked() && !m_database->merge_cooked(root))
        {
            fail(error, "the chunk '" + label + "' lists no assets: " + core::os::path_to_utf8(root));
            return false;
        }
        chunk->mounted = true;
        LOG_INF("content: mounted the chunk '%s' from %s", label.c_str(), core::os::path_to_utf8(root).c_str());
        if (m_events != nullptr)
        {
            m_events->emit<chunk_mounted>(label);
        }
        return true;
    }
} // namespace runtime
