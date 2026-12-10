// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vfs.hpp
 * @brief The virtual filesystem: mount points the asset loaders read through.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/export.hpp>
namespace core
{
    /**
     * @brief One mount point of the @ref vfs: a source of files addressed by
     *        a mount-relative path (`textures/wood.png`).
     *
     * A loose directory (@ref directory_mount) or a packed archive
     * (@ref archive_mount) implements it, and the loaders never notice. Relative
     * paths arrive normalised (`lexically_normal`, generic separators, never
     * escaping the mount with `..`).
     *
     * Implementations must be safe to read from several threads at once —
     * asynchronous asset loads read on the worker pool.
     */
    struct vfs_mount
    {
        virtual ~vfs_mount() = default;

        /** @brief A one-line description for the log (`directory /path/to/assets`). */
        virtual std::string describe() const = 0;

        /** @brief Whether the mount holds a file at @p relative. */
        virtual bool exists(const std::string& relative) const = 0;

        /**
         * @brief Whether the mount hides the file at @p relative from the
         *        mounts below it: a content patch's removed path
         *        (core/vfs/archive.hpp). A lookup stops there, finding nothing.
         *        The default hides nothing.
         */
        virtual bool removes(const std::string& relative) const
        {
            (void)relative;
            return false;
        }

        /**
         * @brief Reads the whole file at @p relative into @p out.
         * @return false with @p error set when the mount holds no such file or it cannot be read.
         */
        virtual bool read(const std::string& relative, std::vector<std::byte>& out, std::string& error) const = 0;

        /**
         * @brief Reads @p size bytes of the file at @p relative, starting
         *        @p offset bytes in, into @p out.
         * @return false with @p error set when the mount holds no such file,
         *         it cannot be read, or it holds fewer than @p offset +
         *         @p size bytes. The default reads the whole file and keeps
         *         the range; a mount that can seek overrides it.
         */
        virtual bool read_range(const std::string& relative,
                                std::uint64_t offset,
                                std::uint64_t size,
                                std::vector<std::byte>& out,
                                std::string& error) const;

        /**
         * @brief The size in bytes of the file at @p relative, or
         *        @c std::nullopt when the mount holds no such file. The
         *        default reads the whole file; a mount that knows its sizes
         *        overrides it.
         */
        virtual std::optional<std::uint64_t> file_size(const std::string& relative) const;

        /**
         * @brief Starts fetching the @p size bytes (the rest of the file when
         *        empty) of the file at @p relative from @p offset ahead of a
         *        read, where the mount's bytes have to arrive before a read
         *        can be served without waiting (the web build's archive over
         *        HTTP, core/vfs/byte_source.hpp); @p done is called when they
         *        arrive or the fetch fails.
         * @return false, with nothing started and @p done never called, when
         *         nothing needs fetching; the default.
         */
        virtual bool fetch(const std::string& relative,
                           std::uint64_t offset,
                           std::optional<std::uint64_t> size,
                           const std::function<void(bool ok, const std::string& error)>& /*done*/) const
        {
            (void)relative;
            (void)offset;
            (void)size;
            return false;
        }

        /**
         * @brief The native filesystem path of @p relative when the mount is
         *        backed by real files (a directory), else an empty path (an
         *        archive). Callers that need a native path — for a cache key
         *        or an OS file API — go through @ref vfs::resolve.
         */
        virtual std::filesystem::path native_path(const std::string& relative) const = 0;

        /** @brief The last modification time of @p relative, or @c std::nullopt when unknown. */
        virtual std::optional<std::filesystem::file_time_type> last_write_time(const std::string& relative) const = 0;

        /** @brief Whether @ref write can store files in this mount. A mount is read-only unless it says otherwise. */
        virtual bool writable() const
        {
            return false;
        }

        /**
         * @brief Writes @p size bytes from @p data to @p relative, creating the
         *        file (and the directories leading to it) or replacing it.
         * @return false with @p error set when the file cannot be written; the
         *         default refuses, for a read-only mount.
         */
        virtual bool write(const std::string& relative, const void* data, std::size_t size, std::string& error)
        {
            (void)relative;
            (void)data;
            (void)size;
            error = "the mount is read-only";
            return false;
        }

        /**
         * @brief Appends to @p names the name of each file directly in the
         *        directory @p relative (empty for the mount's root), in no set
         *        order; subdirectories are not listed. The default lists
         *        nothing, for a mount that cannot enumerate its files.
         */
        virtual void list(const std::string& relative, std::vector<std::string>& names) const
        {
            (void)relative;
            (void)names;
        }

        /**
         * @brief Deletes the file at @p relative.
         * @return false with @p error set when it cannot be deleted; the
         *         default refuses, for a read-only mount.
         */
        virtual bool remove(const std::string& relative, std::string& error)
        {
            (void)relative;
            error = "the mount is read-only";
            return false;
        }
    };

    /**
     * @brief The engine's virtual filesystem: an ordered set of mount points
     *        that a relative asset path is looked up in.
     *
     * Every asset loader (`assets::image`, `assets::sdf_font`,
     * the asset cache and the glTF importer) reads its files through here, so
     * where the assets come from is decided once — the engine mounts the content root
     * (`settings.content.root`: the project's, by default) at start-up,
     * a test mounts a scratch directory — and the loaders stay oblivious.
     *
     * Path rules:
     * - An **absolute** (or root-relative) path bypasses the mounts and names
     *   the native file directly, so a caller with a real path in hand (a
     *   command-line argument, a temp file in a test) can still use it.
     * - A **relative** path is looked up in the mounts, most recently mounted
     *   first, so a later mount shadows an earlier one — how a patch or mod
     *   directory overrides the base assets. A path that no mount holds is
     *   read as it is, relative to the working directory, which keeps the
     *   pre-VFS behaviour working and lets the failure name the file asked
     *   for.
     * - `..` components are normalised away; a relative path that would
     *   escape its mount is treated as not found.
     * - A path that starts with a **mount prefix**, `<prefix>:/` (a name of
     *   at least two lowercase letters, digits or underscores, so a Windows
     *   drive letter is never one), is looked up only in the mounts made
     *   under that prefix and in the unprefixed mounts, where it is the path
     *   `<prefix>/<rest>`: `engine:/fonts/a.ttf` reads `fonts/a.ttf` from a
     *   mount made under the prefix @c engine, unless a higher-priority
     *   unprefixed mount holds `engine/fonts/a.ttf`, which then overrides
     *   it. A path without a prefix never reaches a prefixed mount, and a
     *   prefixed path no mount holds is not found (there is no
     *   working-directory fallback for it).
     *
     * Reads are thread-safe (a shared lock over the mount list); mounting and
     * unmounting take the exclusive lock and belong to the main thread at
     * start-up and shutdown.
     */
    struct ALPHA_API vfs
    {
        vfs() = default;
        vfs(const vfs&) = delete;
        vfs& operator=(const vfs&) = delete;

        /**
         * @brief Adds @p mount as the highest-priority mount, under the mount
         *        prefix @p prefix (see the path rules above; empty for none).
         *        A prefix that is not a valid one is logged and the mount
         *        refused.
         *
         * The VFS shares the mount with whoever else holds it: the engine
         * hands its content root's mount to the asset database, which reads
         * the cooked manifest through it (assets/asset_database.hpp).
         */
        void mount(std::shared_ptr<vfs_mount> mount, std::string_view prefix = {});

        /**
         * @brief Mounts the loose directory @p root (it need not exist yet; a
         *        missing root is logged) under @p prefix, writable unless
         *        @p writable is false.
         */
        void mount_directory(const std::filesystem::path& root, std::string_view prefix = {}, bool writable = true);

        /** @brief Removes every mount. */
        void unmount_all();

        /** @brief Number of mounts. */
        std::size_t mount_count() const;

        /** @brief Whether @p path names a file: a native one when absolute, one in some mount otherwise. */
        bool exists(const std::filesystem::path& path) const;

        /**
         * @brief Whether a mount holds the relative @p path: @ref exists
         *        without the working-directory fallback.
         *
         * For a caller with a source of its own for the files no mount
         * holds (the shader library's embedded registry), which must not
         * read a file that merely sits in the working directory. False for
         * an absolute path, for one that escapes its mount and while nothing
         * is mounted.
         */
        bool mounted(const std::filesystem::path& path) const;

        /**
         * @brief Reads the whole file @p path names into @p out.
         * @param error When non-null, receives a one-line reason on failure.
         * @return false when no file was found or it could not be read; @p out is then empty.
         */
        bool
        read_file(const std::filesystem::path& path, std::vector<std::byte>& out, std::string* error = nullptr) const;

        /**
         * @brief Reads @p size bytes of the file @p path names, starting
         *        @p offset bytes in, into @p out: a part of a large file
         *        (a texture's mips, a clip's next block) without the rest.
         * @param error When non-null, receives a one-line reason on failure.
         * @return false when no file was found, it could not be read or it
         *         holds fewer than @p offset + @p size bytes; @p out is then empty.
         */
        bool read_file_range(const std::filesystem::path& path,
                             std::uint64_t offset,
                             std::uint64_t size,
                             std::vector<std::byte>& out,
                             std::string* error = nullptr) const;

        /**
         * @brief Starts fetching the @p size bytes (the rest of the file when
         *        empty) of the file @p path names from @p offset ahead of a
         *        read, where its mount needs that (@ref vfs_mount::fetch);
         *        @p done is called when they arrive or the fetch fails.
         * @return false, with nothing started and @p done never called, when
         *         nothing needs fetching: a native file, a mount of local
         *         bytes, or no file at all.
         */
        bool fetch(const std::filesystem::path& path,
                   std::uint64_t offset,
                   std::optional<std::uint64_t> size,
                   const std::function<void(bool ok, const std::string& error)>& done) const;

        /** @brief The size in bytes of the file @p path names, or @c std::nullopt when there is none. */
        std::optional<std::uint64_t> file_size(const std::filesystem::path& path) const;

        /** @brief @ref read_file into a string. */
        bool read_text_file(const std::filesystem::path& path, std::string& out, std::string* error = nullptr) const;

        /**
         * @brief Writes @p size bytes from @p data to the file @p path names,
         *        creating it (and any missing parent directory) or replacing it.
         *
         * An absolute path writes that native file. A relative path is written
         * where a later read finds it: into the highest-priority mount that
         * already holds the file, when that mount is writable, otherwise into
         * the highest-priority writable mount; with no writable mount it is
         * written relative to the working directory, the reads' fallback.
         * @param error When non-null, receives a one-line reason on failure.
         * @return false when the file could not be written.
         */
        bool
        write_file(const std::filesystem::path& path, const void* data, std::size_t size, std::string* error = nullptr);

        /** @brief @ref write_file of @p text. */
        bool write_text_file(const std::filesystem::path& path, std::string_view text, std::string* error = nullptr);

        /**
         * @brief The names of the files directly in the directory @p path,
         *        sorted and each once: a native directory's when @p path is
         *        absolute, otherwise those of every mount that can hold the
         *        path (a file shadowed in one mount is still listed once),
         *        falling back to the directory relative to the working
         *        directory, as reads do, when no mount lists any for an
         *        unprefixed path. Subdirectories are not listed.
         */
        std::vector<std::string> list_directory(const std::filesystem::path& path) const;

        /**
         * @brief Deletes the file @p path names: the native file when
         *        absolute, otherwise the one the highest-priority mount
         *        holding it holds, which must be writable, or the file
         *        relative to the working directory when no mount holds an
         *        unprefixed path.
         * @param error When non-null, receives a one-line reason on failure.
         * @return false when there is no such file or it cannot be deleted.
         */
        bool remove_file(const std::filesystem::path& path, std::string* error = nullptr);

        /**
         * @brief The mount-relative path that reaches the native file
         *        @p native — the inverse of @ref resolve, with the mount's
         *        prefix (`engine:/fonts/a.ttf`) for a prefixed mount — or
         *        @c std::nullopt when no mount with native files holds it, or
         *        a higher-priority mount would shadow it under that path.
         *
         * Lets a caller holding a native path or a @ref canonical_key (an
         * asset-cache key, say) store it portably, as the path the VFS
         * resolves on another machine. Case-folded where @ref canonical_key
         * folds.
         */
        std::optional<std::string> virtual_path(const std::filesystem::path& native) const;

        /**
         * @brief The native path @p path resolves to: itself when absolute,
         *        the file in the first mount that holds it otherwise, or
         *        @p path unchanged when no mount does (or the holding mount
         *        has no native files).
         */
        std::filesystem::path resolve(const std::filesystem::path& path) const;

        /**
         * @brief A stable identity for the file @p path names, for cache keys.
         * @ref resolve, then `weakly_canonical` (symlinks and `..` collapsed,
         * made absolute), generic separators, and — on platforms whose
         * filesystems ignore case — folded to lower case. Two spellings of
         * one file (`a/./b.png`, `a/b.png`, `../x/a/b.png`, a mount-relative
         * path and its absolute native path) produce the same key.
         */
        std::string canonical_key(const std::filesystem::path& path) const;

        /** @brief The last modification time of the file @p path names, or @c std::nullopt. */
        std::optional<std::filesystem::file_time_type> last_write_time(const std::filesystem::path& path) const;

        /**
         * @brief Whether @p prefix is a valid mount prefix: at least two
         *        characters, each a lowercase ASCII letter, a digit or an
         *        underscore.
         */
        static bool valid_prefix(std::string_view prefix);

    private:
        // A relative path split into its mount prefix (empty for none) and
        // the normalised rest.
        struct virtual_location
        {
            std::string prefix;
            std::string relative;
        };

        // One mount and the prefix it was made under.
        struct mount_entry
        {
            std::shared_ptr<vfs_mount> mount;
            std::string prefix;
        };

        // Whether @p path names a native file directly rather than a mount entry.
        static bool is_native(const std::filesystem::path& path);

        // The prefix and normalised mount-relative spelling of a relative
        // @p path, or std::nullopt when it would escape the mount.
        static std::optional<virtual_location> mount_relative(const std::filesystem::path& path);

        // The path under which @p entry would hold @p location, or
        // std::nullopt when the entry cannot hold it (a prefixed mount and
        // a path without its prefix).
        static std::optional<std::string> path_in(const mount_entry& entry, const virtual_location& location);

        // The highest-priority mount holding @p location and the path it
        // holds it under; a null mount when none does, or when a mount above
        // any that holds it removes it (vfs_mount::removes), which sets
        // @p removed. The caller holds the lock.
        std::pair<vfs_mount*, std::string> find_locked(const virtual_location& location, bool* removed = nullptr) const;

        // Calls @p mounted with the highest-priority mount holding the
        // relative @p path, or @p native with the path when it is absolute or
        // no mount holds an unprefixed path; a value-initialised result when
        // the path escapes its mount, a mount removes it, or no mount holds a
        // prefixed one.
        template<typename Mounted, typename Native>
        auto
        dispatch(const std::filesystem::path& path, Mounted&& mounted, Native&& native) const -> decltype(native(path));

        // canonical_key without the mount lookup: weakly canonical, generic
        // separators, case-folded where paths ignore case.
        static std::string canonical_form(const std::filesystem::path& native);

        mutable std::shared_mutex m_mutex;
        std::vector<mount_entry> m_mounts; // lowest priority first
    };

    /**
     * @brief The process-wide @ref vfs the asset loaders read through.
     * The engine mounts the content root on it at start-up and unmounts at
     * shutdown; a test mounts whatever directory it needs. With nothing
     * mounted every path is read natively, so code that hands the loaders
     * real paths keeps working unchanged.
     */
    ALPHA_API vfs& default_vfs();
} // namespace core
