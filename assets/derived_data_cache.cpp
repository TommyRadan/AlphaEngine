// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ddc"

#include <assets/derived_data_cache.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <system_error>
#include <tuple>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>

namespace assets
{
    namespace
    {
        constexpr std::array<char, 4> k_magic = {'A', 'D', 'D', 'C'};
        constexpr std::uint32_t k_format_version = 1;
        // magic, format version, payload size, payload digest
        constexpr std::size_t k_header_size = 4 + 4 + 8 + 32;

        void put_u32(std::vector<std::byte>& out, std::uint32_t value)
        {
            for (int i = 0; i < 4; ++i)
            {
                out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFFu));
            }
        }

        void put_u64(std::vector<std::byte>& out, std::uint64_t value)
        {
            for (int i = 0; i < 8; ++i)
            {
                out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFFu));
            }
        }

        std::uint64_t read_le(const std::byte* at, int bytes)
        {
            std::uint64_t value = 0;
            for (int i = 0; i < bytes; ++i)
            {
                value |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(at[i])) << (8 * i);
            }
            return value;
        }

        core::sha256_digest digest_of(std::span<const std::byte> bytes)
        {
            core::sha256 hasher;
            hasher.update(bytes.data(), bytes.size());
            return hasher.finish();
        }

        // Whether @p key is one a derived_data_key makes: 64 lowercase hex digits, so it can name a file.
        bool valid_key(std::string_view key)
        {
            return key.size() == 64 &&
                   std::all_of(
                       key.begin(), key.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
        }

        std::filesystem::path entry_path(const std::filesystem::path& store, std::string_view key)
        {
            return store / core::os::utf8_path(key.substr(0, 2)) / core::os::utf8_path(key);
        }

        // The payload of the entry file @p file, or nullopt when it is not a whole one.
        std::optional<std::vector<std::byte>> parse_entry(std::span<const std::byte> file)
        {
            const bool sized = file.size() >= k_header_size &&
                               std::memcmp(file.data(), k_magic.data(), k_magic.size()) == 0 &&
                               read_le(file.data() + 4, 4) == k_format_version &&
                               read_le(file.data() + 8, 8) == file.size() - k_header_size;
            std::vector<std::byte> payload;
            if (sized)
            {
                payload.assign(file.begin() + static_cast<std::ptrdiff_t>(k_header_size), file.end());
                const core::sha256_digest digest = digest_of(payload);
                if (std::memcmp(digest.data(), file.data() + 16, digest.size()) == 0)
                {
                    return payload;
                }
            }
            return std::nullopt;
        }

        // The payload of the entry file @p path, or nullopt when there is none or it is not whole (removed then).
        std::optional<std::vector<std::byte>> read_entry(const std::filesystem::path& path)
        {
            std::vector<std::byte> file;
            if (!core::os::file_exists(path) || !core::os::read_file(path, file))
            {
                return std::nullopt;
            }
            if (std::optional<std::vector<std::byte>> payload = parse_entry(file))
            {
                return payload;
            }
            LOG_WRN("derived data cache: %s is not a whole entry; removed", core::os::path_to_utf8(path).c_str());
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
            return std::nullopt;
        }

        // Writes @p file to @p path through a file beside it, renamed into place.
        bool write_entry(const std::filesystem::path& path, const std::vector<std::byte>& file, std::string& error)
        {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            std::filesystem::path partial = path;
            partial += ".partial-" + core::guid::generate().to_string();
            if (!core::os::write_file(partial, file.data(), file.size(), &error))
            {
                std::filesystem::remove(partial, ec);
                return false;
            }
            std::filesystem::rename(partial, path, ec);
            if (ec)
            {
                error = ec.message();
                std::filesystem::remove(partial, ec);
                return false;
            }
            return true;
        }

        std::vector<std::byte> entry_file(std::span<const std::byte> bytes)
        {
            std::vector<std::byte> file;
            file.reserve(k_header_size + bytes.size());
            for (const char c : k_magic)
            {
                file.push_back(static_cast<std::byte>(c));
            }
            put_u32(file, k_format_version);
            put_u64(file, bytes.size());
            const core::sha256_digest digest = digest_of(bytes);
            for (const std::uint8_t b : digest)
            {
                file.push_back(static_cast<std::byte>(b));
            }
            file.insert(file.end(), bytes.begin(), bytes.end());
            return file;
        }

        // Every entry file of @p store with its time and size.
        std::vector<std::tuple<std::filesystem::file_time_type, std::uint64_t, std::filesystem::path>>
        entries_of(const std::filesystem::path& store)
        {
            std::vector<std::tuple<std::filesystem::file_time_type, std::uint64_t, std::filesystem::path>> entries;
            std::error_code ec;
            for (std::filesystem::recursive_directory_iterator it{store, ec}, end; !ec && it != end; it.increment(ec))
            {
                std::error_code entry_ec;
                if (!it->is_regular_file(entry_ec) || !valid_key(core::os::path_to_utf8(it->path().filename())))
                {
                    continue;
                }
                const std::uint64_t size = it->file_size(entry_ec);
                const std::filesystem::file_time_type time = it->last_write_time(entry_ec);
                if (!entry_ec)
                {
                    entries.emplace_back(time, size, it->path());
                }
            }
            return entries;
        }
        // A URI as a relative path: percent escapes decoded.
        std::string decode_uri(std::string_view uri)
        {
            std::string out;
            for (std::size_t i = 0; i < uri.size(); ++i)
            {
                const auto hex = [](char c) -> int
                {
                    if (c >= '0' && c <= '9')
                    {
                        return c - '0';
                    }
                    if (c >= 'a' && c <= 'f')
                    {
                        return c - 'a' + 10;
                    }
                    if (c >= 'A' && c <= 'F')
                    {
                        return c - 'A' + 10;
                    }
                    return -1;
                };
                if (uri[i] == '%' && i + 2 < uri.size() && hex(uri[i + 1]) >= 0 && hex(uri[i + 2]) >= 0)
                {
                    out += static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2]));
                    i += 2;
                }
                else
                {
                    out += uri[i];
                }
            }
            return out;
        }

        // The files the glTF or GLB @p file reads besides itself (its buffers' and images' URIs that are no data
        // URIs), each by its URI, in the order the file names them.
        std::vector<std::pair<std::string, std::filesystem::path>> gltf_dependencies(const std::filesystem::path& file)
        {
            std::vector<std::byte> bytes;
            if (!core::os::read_file(file, bytes))
            {
                return {};
            }
            std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
            // A GLB's JSON is its first chunk: a 12-byte header, then the chunk's length and type.
            if (bytes.size() >= 20 && text.substr(0, 4) == "glTF" && text.substr(16, 4) == "JSON")
            {
                std::uint32_t length = 0;
                for (int i = 0; i < 4; ++i)
                {
                    length |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[12 + i])) << (8 * i);
                }
                text = text.substr(20, std::min<std::size_t>(length, bytes.size() - 20));
            }
            const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
            std::vector<std::pair<std::string, std::filesystem::path>> files;
            if (!document.is_object())
            {
                return files;
            }
            for (const char* list : {"buffers", "images"})
            {
                const auto entries = document.find(list);
                if (entries == document.end() || !entries->is_array())
                {
                    continue;
                }
                for (const nlohmann::json& entry : *entries)
                {
                    const auto uri = entry.is_object() ? entry.find("uri") : entry.end();
                    if (uri != entry.end() && uri->is_string() && !uri->get<std::string>().starts_with("data:"))
                    {
                        const std::string decoded = decode_uri(uri->get<std::string>());
                        files.emplace_back(decoded, file.parent_path() / core::os::utf8_path(decoded));
                    }
                }
            }
            return files;
        }

    } // namespace

    void add_gltf_files(derived_data_key& key, const std::filesystem::path& gltf)
    {
        key.add_file("source", gltf);
        for (const auto& [uri, path] : gltf_dependencies(gltf))
        {
            key.add_file("dependency:" + uri, path);
        }
    }

    derived_data_key::derived_data_key(std::string_view processor, std::uint32_t version)
    {
        const std::string head = "alphaengine.derived_data/1";
        add_field("format", "text", head.data(), head.size());
        add_field("processor", "text", processor.data(), processor.size());
        const std::string text = std::to_string(version);
        add_field("version", "text", text.data(), text.size());
    }

    void derived_data_key::add_field(std::string_view label, std::string_view kind, const void* data, std::size_t size)
    {
        // Each field as its label, its kind and its length before its bytes, so no two lists of fields hash alike.
        const std::string head = std::string{label} + '\0' + std::string{kind} + '\0' + std::to_string(size) + '\0';
        m_hasher.update(head);
        m_hasher.update(data, size);
    }

    void derived_data_key::add(std::string_view label, std::span<const std::byte> bytes)
    {
        add_field(label, "bytes", bytes.data(), bytes.size());
    }

    void derived_data_key::add(std::string_view label, std::string_view text)
    {
        add_field(label, "text", text.data(), text.size());
    }

    void derived_data_key::add_file(std::string_view label, const std::filesystem::path& path)
    {
        std::vector<std::byte> bytes;
        if (core::os::file_exists(path) && core::os::read_file(path, bytes))
        {
            add_field(label, "file", bytes.data(), bytes.size());
        }
        else
        {
            add_field(label, "missing", nullptr, 0);
        }
    }

    std::string derived_data_key::finish()
    {
        return core::sha256::to_hex(m_hasher.finish());
    }

    derived_data_cache::derived_data_cache(std::filesystem::path local,
                                           std::filesystem::path shared,
                                           std::uint64_t local_limit)
        : m_local{std::move(local)}, m_shared{std::move(shared)}, m_limit{local_limit}
    {
    }

    std::filesystem::path derived_data_cache::default_local_directory()
    {
        if (const std::optional<std::string> set = core::os::environment_variable("ALPHAENGINE_DDC");
            set.has_value() && !set->empty())
        {
            return core::os::utf8_path(*set);
        }
        std::filesystem::path base;
#if defined(_WIN32)
        if (const std::optional<std::string> appdata = core::os::environment_variable("LOCALAPPDATA"))
        {
            base = core::os::utf8_path(*appdata);
        }
#elif defined(__APPLE__)
        if (const std::optional<std::string> home = core::os::environment_variable("HOME"))
        {
            base = core::os::utf8_path(*home) / "Library" / "Caches";
        }
#else
        if (const std::optional<std::string> xdg = core::os::environment_variable("XDG_CACHE_HOME");
            xdg.has_value() && !xdg->empty())
        {
            base = core::os::utf8_path(*xdg);
        }
        else if (const std::optional<std::string> home = core::os::environment_variable("HOME"))
        {
            base = core::os::utf8_path(*home) / ".cache";
        }
#endif
        return base.empty() ? base : base / "AlphaEngine" / "ddc";
    }

    std::optional<std::vector<std::byte>> derived_data_cache::get(std::string_view key)
    {
        if (!valid_key(key))
        {
            m_misses.fetch_add(1, std::memory_order_relaxed);
            return std::nullopt;
        }
        if (!m_local.empty())
        {
            const std::filesystem::path path = entry_path(m_local, key);
            if (std::optional<std::vector<std::byte>> payload = read_entry(path))
            {
                // A hit is a use: trimming keeps what was used most recently.
                std::error_code ignored;
                std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now(), ignored);
                m_hits.fetch_add(1, std::memory_order_relaxed);
                return payload;
            }
        }
        if (m_remote != nullptr)
        {
            if (std::optional<std::vector<std::byte>> file = m_remote->get(key))
            {
                if (std::optional<std::vector<std::byte>> payload = parse_entry(*file))
                {
                    if (!m_local.empty())
                    {
                        std::string error;
                        write_entry(entry_path(m_local, key), *file, error);
                    }
                    m_hits.fetch_add(1, std::memory_order_relaxed);
                    m_shared_hits.fetch_add(1, std::memory_order_relaxed);
                    return payload;
                }
                LOG_WRN("derived data cache: %s handed back an entry that is not whole for %.*s",
                        m_remote->describe().c_str(),
                        static_cast<int>(key.size()),
                        key.data());
            }
        }
        if (!m_shared.empty())
        {
            if (std::optional<std::vector<std::byte>> payload = read_entry(entry_path(m_shared, key)))
            {
                if (!m_local.empty())
                {
                    std::string error;
                    write_entry(entry_path(m_local, key), entry_file(*payload), error);
                }
                m_hits.fetch_add(1, std::memory_order_relaxed);
                m_shared_hits.fetch_add(1, std::memory_order_relaxed);
                return payload;
            }
        }
        m_misses.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }

    bool derived_data_cache::put(std::string_view key, std::span<const std::byte> bytes)
    {
        if (!valid_key(key))
        {
            return false;
        }
        const std::vector<std::byte> file = entry_file(bytes);
        bool ok = true;
        for (const std::filesystem::path* store : {&m_local, &m_shared})
        {
            if (store->empty())
            {
                continue;
            }
            std::string error;
            if (!write_entry(entry_path(*store, key), file, error))
            {
                LOG_WRN("derived data cache: could not store %.*s in %s: %s",
                        static_cast<int>(key.size()),
                        key.data(),
                        core::os::path_to_utf8(*store).c_str(),
                        error.c_str());
                ok = false;
            }
        }
        if (m_remote != nullptr && !m_remote->put(key, file))
        {
            ok = false;
        }
        return ok;
    }

    std::optional<std::vector<std::byte>> derived_data_cache::get_entry(std::string_view key)
    {
        if (!valid_key(key) || m_local.empty())
        {
            return std::nullopt;
        }
        const std::filesystem::path path = entry_path(m_local, key);
        if (!read_entry(path).has_value())
        {
            return std::nullopt;
        }
        std::error_code ignored;
        std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now(), ignored);
        std::vector<std::byte> file;
        if (!core::os::read_file(path, file))
        {
            return std::nullopt;
        }
        return file;
    }

    bool derived_data_cache::put_entry(std::string_view key, std::span<const std::byte> entry)
    {
        if (!valid_key(key) || m_local.empty() || !parse_entry(entry).has_value())
        {
            return false;
        }
        std::string error;
        return write_entry(entry_path(m_local, key), std::vector<std::byte>(entry.begin(), entry.end()), error);
    }

    std::uint64_t derived_data_cache::local_size() const
    {
        std::uint64_t total = 0;
        if (!m_local.empty())
        {
            for (const auto& [time, size, path] : entries_of(m_local))
            {
                total += size;
            }
        }
        return total;
    }

    derived_data_trim derived_data_cache::trim()
    {
        derived_data_trim result;
        if (m_local.empty())
        {
            return result;
        }
        auto entries = entries_of(m_local);
        for (const auto& [time, size, path] : entries)
        {
            result.kept_bytes += size;
        }
        if (result.kept_bytes <= m_limit)
        {
            return result;
        }
        // Oldest first; ties by path, so a trim deletes the same entries wherever it runs.
        std::sort(entries.begin(), entries.end());
        for (const auto& [time, size, path] : entries)
        {
            if (result.kept_bytes <= m_limit)
            {
                break;
            }
            std::error_code ec;
            if (std::filesystem::remove(path, ec))
            {
                result.kept_bytes -= size;
                ++result.removed;
            }
        }
        return result;
    }
} // namespace assets
