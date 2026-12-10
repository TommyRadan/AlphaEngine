// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file content_chunks.hpp
 * @brief The project's content chunks as the running game sees them: which
 *        are installed, owned and mounted, and mounting one later (a
 *        downloadable pack the player bought while playing).
 *
 * A cook writes each chunk a project names (assets/content_chunks.hpp)
 * beside the content root, @c content.<chunk> or @c content.<chunk>.apak;
 * a chunk is **installed** when that is there, looked at again each time
 * it is asked, so a pack the player downloads while playing is found
 * without a restart. At start the engine mounts
 * every installed chunk it owns whose requirements it mounted, in the
 * project's order, each above the content root so its files read as the
 * base's do, and merges its asset manifest into the asset database
 * (@c assets::asset_database::merge_cooked); @ref content_chunks::mount
 * mounts one later, emitting @ref chunk_mounted on the event bus (Lua's
 * @c "chunk_mounted"). Ownership is a platform's to say, through
 * @ref content_entitlements, which a plugin installs; without one every
 * installed chunk is owned.
 *
 * Over loose content (a tools build running a project's sources) there are
 * no chunk roots: every chunk's assets are in the content root, so every
 * chunk reads as installed, owned and mounted.
 *
 * **Content patches** (assets/content_patches.hpp, made by
 * @c alpha_cook --patch-against) lie beside the root they patch. At start
 * the engine mounts the base content's above the content root, in version
 * order from the version its manifest names (else the project's
 * @c content_version), refusing with a logged reason one that applies to
 * another version, and has the asset database read the top one's manifest
 * (@ref content_chunks::patch_base), so an asset a patch removed is gone by
 * path and by GUID; a chunk's patches are mounted above the chunk as it is
 * mounted. @ref content_chunks::version, and @ref content_version, say
 * which version the base content is at once patched, which the log and
 * the crash reports name.
 *
 * Main-thread-only.
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    struct asset_database;
    struct content_chunk;
} // namespace assets

namespace core
{
    struct event_bus;
    struct vfs;
} // namespace core

namespace runtime
{
    /** @brief Emitted on the event bus when a chunk is mounted after start (Lua's @c "chunk_mounted"). */
    struct chunk_mounted
    {
        /** @brief The chunk's name. */
        std::string name;
    };

    /**
     * @brief Which content chunks the player owns: a platform's store or
     *        entitlement service, implemented by a plugin and installed with
     *        @ref content_chunks::set_entitlements. The engine asks it before
     *        it mounts a chunk.
     */
    class ALPHA_API content_entitlements
    {
    public:
        virtual ~content_entitlements() = default;

        /** @brief Whether the player owns the chunk @p name. */
        virtual bool owns(std::string_view name) const = 0;
    };

    /** @brief One chunk as the running game sees it. */
    struct chunk_state
    {
        /** @brief Its name, as the project names it. */
        std::string name;
        /** @brief The chunks it requires besides the base one. */
        std::vector<std::string> required;
        /** @brief Whether the game ships with it, or it is a downloadable pack. */
        bool ships{true};
        /** @brief Whether its content root is beside the game's. */
        bool installed{false};
        /** @brief Whether its files and assets are readable. */
        bool mounted{false};
    };

    /** @brief The project's content chunks (see the file comment). */
    class ALPHA_API content_chunks
    {
    public:
        content_chunks();
        ~content_chunks();
        content_chunks(const content_chunks&) = delete;
        content_chunks& operator=(const content_chunks&) = delete;

        /**
         * @brief Takes the project's chunks, @p chunks, of the content root
         *        @p content_root (a directory or an archive), mounted on
         *        @p files and listed in @p database, emitting on @p events
         *        (each may be null); @p loose says the content is a project's
         *        sources rather than cooked, so every chunk is in its root.
         */
        void configure(const std::vector<assets::content_chunk>& chunks,
                       std::filesystem::path content_root,
                       bool loose,
                       core::vfs* files,
                       assets::asset_database* database,
                       core::event_bus* events);

        /**
         * @brief Mounts on @p files, above the content root @p content_root
         *        it holds mounted, the content patches beside it that apply,
         *        in version order from the version its manifest names, else
         *        @p version (the project's), logging each it refuses with the
         *        reason. Over @p loose content (sources) it mounts none.
         * @return The version the content is at, which @ref version gives
         *         from then on.
         */
        const std::string&
        patch_base(const std::filesystem::path& content_root, std::string version, bool loose, core::vfs& files);

        /**
         * @brief The top content patch @ref patch_base mounted, whose
         *        manifest the asset database reads in place of the content
         *        root's; none when it mounted none.
         */
        const std::optional<std::filesystem::path>& top_base_patch() const noexcept
        {
            return m_top_base_patch;
        }

        /** @brief The version the base content is at, patched; empty when it names none. */
        const std::string& version() const noexcept
        {
            return m_version;
        }

        /** @brief Mounts every installed, owned chunk whose requirements are mounted, in the project's order. */
        void mount_installed();

        /** @brief Installs @p entitlements (null for none, every installed chunk owned); it must outlive its use. */
        void set_entitlements(const content_entitlements* entitlements) noexcept;

        /** @brief Every chunk the project names, in its order, each installed as it is now. */
        const std::vector<chunk_state>& chunks() const;

        /** @brief The chunk @p name, or null when the project names none of that name. */
        const chunk_state* find(std::string_view name) const noexcept;

        /** @brief Whether @p name is installed now; false for a name the project does not have. */
        bool is_installed(std::string_view name) const;

        /** @brief Whether the player owns @p name (see @ref content_entitlements). */
        bool is_owned(std::string_view name) const;

        /** @brief Whether @p name is mounted. */
        bool is_mounted(std::string_view name) const noexcept;

        /**
         * @brief Mounts the chunk @p name: its files above the content root
         *        and its assets into the database, then emits
         *        @ref chunk_mounted. True when it is mounted, by this call or
         *        before; false, with @p error set, when it is unknown, not
         *        installed, not owned, or requires a chunk not mounted.
         */
        bool mount(std::string_view name, std::string* error = nullptr);

    private:
        chunk_state* find_mutable(std::string_view name) noexcept;
        // Looks at the content root again for every chunk not mounted.
        void refresh_installed() const;

        // Mounts on @p files the patches of @p chunk's root @p root that apply to it at @p version, logging the rest;
        // the top one mounted, if any.
        static std::optional<std::filesystem::path> mount_patches(const std::filesystem::path& root,
                                                                  std::string_view chunk,
                                                                  std::string version,
                                                                  core::vfs& files,
                                                                  std::string* reached);

        mutable std::vector<chunk_state> m_chunks;
        std::string m_version;
        std::string m_unpatched_version;
        std::optional<std::filesystem::path> m_top_base_patch;
        std::filesystem::path m_content_root;
        bool m_loose{false};
        core::vfs* m_files{nullptr};
        assets::asset_database* m_database{nullptr};
        core::event_bus* m_events{nullptr};
        const content_entitlements* m_entitlements{nullptr};
    };

    /**
     * @brief The version the engine's base content is at, patched, as its
     *        @ref content_chunks last said (@ref content_chunks::patch_base);
     *        empty before or when the content names none.
     */
    ALPHA_API std::string content_version();
} // namespace runtime
