// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file derived_data_cache.hpp
 * @brief The derived data cache: what a processor made (a cooked texture,
 *        a cooked model, an encoded clip), kept by a key of everything it
 *        was made from, so the same inputs are processed once — on this
 *        machine, or on any machine sharing a folder.
 *
 * **Keys.** A @ref derived_data_key is the SHA-256 (core/sha256.hpp) of the
 * processor's name and version, then every input given to it in order,
 * each with its label and length: the source's bytes, every file the
 * processor reads besides (a glTF's buffers and images), the meta's import
 * settings in canonical form and the engine features that change the
 * output. A processor's version is bumped whenever its output changes for
 * the same inputs, which retires every entry it made. Inputs are hashed,
 * never trusted: a key says nothing a machine could forge to another.
 *
 * **Stores.** Entries are files, @c <store>/<first two digits>/<key>, each
 * a header (@c "ADDC", a format version, the payload's size and its
 * SHA-256) and the payload; a read that does not match its header is a
 * miss, and the bad file is removed. Each file is written beside its place
 * and renamed into it, so readers, and other machines writing the same
 * key, see a whole entry or none. @ref derived_data_cache::get reads the
 * local store, then the shared one (a network folder a team points every
 * machine at), copying a shared hit into the local store;
 * @ref derived_data_cache::put writes both. The local store is kept under
 * its size limit by @ref derived_data_cache::trim, which deletes the
 * entries read or written longest ago (a hit touches its file's time); the
 * shared store is the team's to trim.
 *
 * Thread-safe: any thread may get and put at once.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/sha256.hpp>

namespace assets
{
    /** @brief The key of one derived datum (see the file comment): build it, then @ref finish it. */
    class ALPHA_API derived_data_key
    {
    public:
        /** @brief Starts the key of what @p processor, at @p version, makes. */
        derived_data_key(std::string_view processor, std::uint32_t version);

        /** @brief Adds the input @p label, whose content is @p bytes. */
        void add(std::string_view label, std::span<const std::byte> bytes);

        /** @brief Adds the input @p label, whose content is @p text. */
        void add(std::string_view label, std::string_view text);

        /**
         * @brief Adds the file @p path, read whole, as the input @p label;
         *        a file that cannot be read is added as missing, so it keys
         *        apart from any content it could have.
         */
        void add_file(std::string_view label, const std::filesystem::path& path);

        /** @brief The key: 64 lowercase hex digits. The builder is spent afterwards. */
        std::string finish();

    private:
        void add_field(std::string_view label, std::string_view kind, const void* data, std::size_t size);

        core::sha256 m_hasher;
    };

    /**
     * @brief Adds the glTF or GLB file @p gltf to @p key as the input
     *        @c "source", and each file it reads besides (its buffers' and
     *        images' URIs that are no data URIs, in the order it names them)
     *        as @c "dependency:<uri>": what keys anything made from a model.
     */
    ALPHA_API void add_gltf_files(derived_data_key& key, const std::filesystem::path& gltf);

    /**
     * @brief The files the glTF or GLB file @p gltf reads besides itself —
     *        its buffers' and images' URIs that are no data URIs, decoded —
     *        each by its URI and its path beside @p gltf, in the order the
     *        file names them; none when it cannot be read.
     */
    ALPHA_API std::vector<std::pair<std::string, std::filesystem::path>>
    gltf_dependencies(const std::filesystem::path& gltf);

    /**
     * @brief A shared store a @ref derived_data_cache reaches through a
     *        protocol of its own (an HTTP server, assets/ddc_http.hpp), in
     *        whole entry files — header and payload — so the cache checks
     *        each against its digest as it does its own files.
     */
    class ALPHA_API derived_data_remote
    {
    public:
        virtual ~derived_data_remote() = default;

        /** @brief The entry file stored under @p key, or @c std::nullopt. */
        virtual std::optional<std::vector<std::byte>> get(std::string_view key) = 0;

        /** @brief Stores the entry file @p entry under @p key; false when it could not. */
        virtual bool put(std::string_view key, std::span<const std::byte> entry) = 0;

        /** @brief A one-line description for the log. */
        virtual std::string describe() const = 0;
    };

    /** @brief What @ref derived_data_cache::trim did. */
    struct derived_data_trim
    {
        /** @brief Entries deleted. */
        std::size_t removed{0};
        /** @brief Bytes the local store holds afterwards. */
        std::uint64_t kept_bytes{0};
    };

    /** @brief A local store and an optional shared one (see the file comment). */
    class ALPHA_API derived_data_cache
    {
    public:
        /** @brief The local store's size limit when none is given: 10 GiB. */
        static constexpr std::uint64_t default_limit = 10ull << 30;

        /**
         * @brief A cache over the local store @p local and, when not empty,
         *        the shared store @p shared, the local one kept under
         *        @p local_limit bytes by @ref trim. Neither directory need
         *        exist; each is made on the first write.
         */
        explicit derived_data_cache(std::filesystem::path local,
                                    std::filesystem::path shared = {},
                                    std::uint64_t local_limit = default_limit);

        /**
         * @brief Where the local store is by default: @c ALPHAENGINE_DDC when
         *        set, else @c AlphaEngine/ddc in the user's cache directory
         *        (@c %LOCALAPPDATA%, @c ~/Library/Caches, @c $XDG_CACHE_HOME
         *        or @c ~/.cache); empty when there is none.
         */
        static std::filesystem::path default_local_directory();

        /** @brief The payload stored under @p key, local first, or @c std::nullopt; counts a hit or a miss. */
        std::optional<std::vector<std::byte>> get(std::string_view key);

        /**
         * @brief Stores @p bytes under @p key in the local store and the
         *        shared one; false, logged as a warning, when a store cannot
         *        be written (the caller has its result either way).
         */
        bool put(std::string_view key, std::span<const std::byte> bytes);

        /**
         * @brief Installs @p remote, a shared store read after the local
         *        store misses, before the shared folder, and written with
         *        both (@c nullptr for none); it must outlive its use here.
         */
        void set_remote(derived_data_remote* remote) noexcept
        {
            m_remote = remote;
        }

        /**
         * @brief The whole entry file the local store holds under @p key,
         *        checked against its digest, or @c std::nullopt: what a
         *        server hands a remote client. Touches the entry as a hit does
         *        and counts nothing.
         */
        std::optional<std::vector<std::byte>> get_entry(std::string_view key);

        /**
         * @brief Stores the entry file @p entry under @p key in the local
         *        store, when it is a whole one (its header matches its
         *        payload); what a server does with a remote client's put.
         */
        bool put_entry(std::string_view key, std::span<const std::byte> entry);

        /** @brief Deletes the local entries used longest ago until the store is within its limit. */
        derived_data_trim trim();

        /** @brief Bytes the local store's entries hold. */
        std::uint64_t local_size() const;

        /** @brief The local store. */
        const std::filesystem::path& local() const noexcept
        {
            return m_local;
        }

        /** @brief The shared store, or an empty path. */
        const std::filesystem::path& shared() const noexcept
        {
            return m_shared;
        }

        /** @brief Gets answered from either store since construction. */
        std::size_t hits() const noexcept
        {
            return m_hits.load(std::memory_order_relaxed);
        }

        /** @brief Gets of those answered from the shared store. */
        std::size_t shared_hits() const noexcept
        {
            return m_shared_hits.load(std::memory_order_relaxed);
        }

        /** @brief Gets neither store could answer. */
        std::size_t misses() const noexcept
        {
            return m_misses.load(std::memory_order_relaxed);
        }

    private:
        std::filesystem::path m_local;
        std::filesystem::path m_shared;
        std::uint64_t m_limit;
        derived_data_remote* m_remote{nullptr};
        std::atomic<std::size_t> m_hits{0};
        std::atomic<std::size_t> m_shared_hits{0};
        std::atomic<std::size_t> m_misses{0};
    };
} // namespace assets
