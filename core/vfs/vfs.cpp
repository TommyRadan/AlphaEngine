// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/vfs/vfs.hpp>

#include <algorithm>
#include <mutex>
#include <system_error>
#include <utility>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/directory_mount.hpp>

namespace core
{
    bool vfs::is_native(const std::filesystem::path& path)
    {
        // A root-relative path ("/textures/x.png", "C:x" on Windows) names a
        // place on the native filesystem too, never a mount entry.
        return path.is_absolute() || path.has_root_path();
    }

    bool vfs::valid_prefix(std::string_view prefix)
    {
        return prefix.size() >= 2 &&
               std::all_of(prefix.begin(),
                           prefix.end(),
                           [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
    }

    std::optional<vfs::virtual_location> vfs::mount_relative(const std::filesystem::path& path)
    {
        virtual_location location;
        std::filesystem::path rest = path;
        const std::string spelled = os::generic_path_to_utf8(path);
        if (const std::size_t colon = spelled.find(":/");
            colon != std::string::npos && valid_prefix(std::string_view{spelled}.substr(0, colon)))
        {
            location.prefix = spelled.substr(0, colon);
            rest = os::utf8_path(spelled.substr(colon + 2));
        }
        std::string text = os::generic_path_to_utf8(rest.lexically_normal());
        if (text.empty() || text == "." || text == ".." || text.starts_with("../") || text.starts_with("/"))
        {
            return std::nullopt;
        }
        location.relative = std::move(text);
        return location;
    }

    std::optional<std::string> vfs::path_in(const mount_entry& entry, const virtual_location& location)
    {
        if (entry.prefix.empty())
        {
            return location.prefix.empty() ? location.relative : location.prefix + "/" + location.relative;
        }
        if (entry.prefix == location.prefix)
        {
            return location.relative;
        }
        return std::nullopt;
    }

    std::pair<vfs_mount*, std::string> vfs::find_locked(const virtual_location& location, bool* removed) const
    {
        for (auto it = m_mounts.rbegin(); it != m_mounts.rend(); ++it)
        {
            std::optional<std::string> held = path_in(*it, location);
            if (!held.has_value())
            {
                continue;
            }
            if (it->mount->exists(*held))
            {
                return {it->mount.get(), std::move(*held)};
            }
            if (it->mount->removes(*held))
            {
                if (removed != nullptr)
                {
                    *removed = true;
                }
                break;
            }
        }
        return {nullptr, std::string{}};
    }

    void vfs::mount(std::shared_ptr<vfs_mount> mount, std::string_view prefix)
    {
        if (mount == nullptr)
        {
            return;
        }
        if (!prefix.empty() && !valid_prefix(prefix))
        {
            LOG_ERR("VFS: '%.*s' is not a mount prefix (two or more of a-z, 0-9 and _); %s not mounted",
                    static_cast<int>(prefix.size()),
                    prefix.data(),
                    mount->describe().c_str());
            return;
        }
        if (prefix.empty())
        {
            LOG_INF("VFS: mounted %s", mount->describe().c_str());
        }
        else
        {
            LOG_INF("VFS: mounted %s under %.*s:/",
                    mount->describe().c_str(),
                    static_cast<int>(prefix.size()),
                    prefix.data());
        }
        std::unique_lock lock{m_mutex};
        m_mounts.push_back(mount_entry{std::move(mount), std::string{prefix}});
    }

    void vfs::mount_directory(const std::filesystem::path& root, std::string_view prefix, bool writable)
    {
        std::error_code error;
        if (!std::filesystem::is_directory(root, error))
        {
            LOG_INF("VFS: asset directory %s does not exist yet; relative asset paths fall back to the working "
                    "directory until it does",
                    os::path_to_utf8(root).c_str());
        }
        mount(std::make_unique<directory_mount>(root, writable), prefix);
    }

    void vfs::unmount_all()
    {
        std::unique_lock lock{m_mutex};
        m_mounts.clear();
    }

    std::size_t vfs::mount_count() const
    {
        std::shared_lock lock{m_mutex};
        return m_mounts.size();
    }

    bool vfs::exists(const std::filesystem::path& path) const
    {
        if (is_native(path))
        {
            return os::file_exists(path);
        }
        const std::optional<virtual_location> location = mount_relative(path);
        if (!location.has_value())
        {
            return false;
        }
        bool removed = false;
        {
            std::shared_lock lock{m_mutex};
            if (find_locked(*location, &removed).first != nullptr)
            {
                return true;
            }
        }
        return !removed && location->prefix.empty() && os::file_exists(path);
    }

    bool vfs::mounted(const std::filesystem::path& path) const
    {
        if (is_native(path))
        {
            return false;
        }
        const std::optional<virtual_location> location = mount_relative(path);
        if (!location.has_value())
        {
            return false;
        }
        std::shared_lock lock{m_mutex};
        return find_locked(*location).first != nullptr;
    }

    bool vfs_mount::read_range(const std::string& relative,
                               std::uint64_t offset,
                               std::uint64_t size,
                               std::vector<std::byte>& out,
                               std::string& error) const
    {
        std::vector<std::byte> whole;
        out.clear();
        if (!read(relative, whole, error))
        {
            return false;
        }
        if (offset > whole.size() || size > whole.size() - offset)
        {
            error = "range past the end of the file";
            return false;
        }
        const auto first = whole.begin() + static_cast<std::ptrdiff_t>(offset);
        out.assign(first, first + static_cast<std::ptrdiff_t>(size));
        return true;
    }

    std::optional<std::uint64_t> vfs_mount::file_size(const std::string& relative) const
    {
        std::vector<std::byte> whole;
        std::string error;
        if (!read(relative, whole, error))
        {
            return std::nullopt;
        }
        return whole.size();
    }

    template<typename Mounted, typename Native>
    auto
    vfs::dispatch(const std::filesystem::path& path, Mounted&& mounted, Native&& native) const -> decltype(native(path))
    {
        if (is_native(path))
        {
            return native(path);
        }
        const std::optional<virtual_location> location = mount_relative(path);
        if (!location.has_value())
        {
            return decltype(native(path)){};
        }
        bool removed = false;
        {
            std::shared_lock lock{m_mutex};
            if (const auto [mount, held] = find_locked(*location, &removed); mount != nullptr)
            {
                return mounted(*mount, held);
            }
        }
        if (removed || !location->prefix.empty())
        {
            return decltype(native(path)){};
        }
        return native(path);
    }

    bool vfs::read_file_range(const std::filesystem::path& path,
                              std::uint64_t offset,
                              std::uint64_t size,
                              std::vector<std::byte>& out,
                              std::string* error) const
    {
        out.clear();
        std::string reason = "no mount holds the path, or it escapes its mount";
        const bool ok = dispatch(
            path,
            [&](const vfs_mount& mount, const std::string& relative)
            { return mount.read_range(relative, offset, size, out, reason); },
            [&](const std::filesystem::path& native)
            { return os::read_file_range(native, offset, size, out, &reason); });
        if (!ok && error != nullptr)
        {
            *error = reason;
        }
        return ok;
    }

    bool vfs::fetch(const std::filesystem::path& path,
                    std::uint64_t offset,
                    std::optional<std::uint64_t> size,
                    const std::function<void(bool ok, const std::string& error)>& done) const
    {
        return dispatch(
            path,
            [&](const vfs_mount& mount, const std::string& relative)
            { return mount.fetch(relative, offset, size, done); },
            [](const std::filesystem::path& /*native*/) { return false; });
    }

    std::optional<std::uint64_t> vfs::file_size(const std::filesystem::path& path) const
    {
        return dispatch(
            path,
            [](const vfs_mount& mount, const std::string& relative) { return mount.file_size(relative); },
            [](const std::filesystem::path& native) { return os::file_size(native); });
    }

    bool vfs::read_file(const std::filesystem::path& path, std::vector<std::byte>& out, std::string* error) const
    {
        out.clear();
        std::string reason = "no mount holds the path, or it escapes its mount";
        const bool ok = dispatch(
            path,
            [&](const vfs_mount& mount, const std::string& relative) { return mount.read(relative, out, reason); },
            [&](const std::filesystem::path& native) { return os::read_file(native, out, &reason); });
        if (!ok && error != nullptr)
        {
            *error = reason;
        }
        return ok;
    }

    bool vfs::read_text_file(const std::filesystem::path& path, std::string& out, std::string* error) const
    {
        std::vector<std::byte> bytes;
        if (!read_file(path, bytes, error))
        {
            out.clear();
            return false;
        }
        out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        return true;
    }

    std::filesystem::path vfs::resolve(const std::filesystem::path& path) const
    {
        if (is_native(path))
        {
            return path;
        }
        const std::optional<virtual_location> location = mount_relative(path);
        if (!location.has_value())
        {
            return path;
        }
        std::shared_lock lock{m_mutex};
        if (const auto [mount, held] = find_locked(*location); mount != nullptr)
        {
            std::filesystem::path native = mount->native_path(held);
            return native.empty() ? path : native;
        }
        return path;
    }

    std::string vfs::canonical_key(const std::filesystem::path& path) const
    {
        return canonical_form(resolve(path));
    }

    std::string vfs::canonical_form(const std::filesystem::path& native)
    {
        std::error_code error;
        std::filesystem::path canonical = std::filesystem::weakly_canonical(native, error);
        if (error)
        {
            canonical = std::filesystem::absolute(native, error);
        }
        if (error)
        {
            canonical = native;
        }
        std::string key = os::generic_path_to_utf8(canonical.lexically_normal());
        if (os::case_insensitive_paths())
        {
            key = os::fold_path_case(std::move(key));
        }
        return key;
    }

    bool vfs::write_file(const std::filesystem::path& path, const void* data, std::size_t size, std::string* error)
    {
        std::string reason;
        auto finish = [&](bool ok)
        {
            if (!ok && error != nullptr)
            {
                *error = reason;
            }
            return ok;
        };

        // A native target (absolute, or the working-directory fallback) gets
        // its missing parent directories, as a mount's does.
        auto write_native = [&](const std::filesystem::path& target)
        {
            std::error_code ignored;
            if (target.has_parent_path())
            {
                std::filesystem::create_directories(target.parent_path(), ignored);
            }
            return os::write_file(target, data, size, &reason);
        };

        if (is_native(path))
        {
            return finish(write_native(path));
        }

        const std::optional<virtual_location> location = mount_relative(path);
        if (!location.has_value())
        {
            reason = "path escapes the mount";
            return finish(false);
        }
        {
            std::shared_lock lock{m_mutex};
            vfs_mount* target = nullptr;
            std::string target_path;
            if (auto [mount, held] = find_locked(*location); mount != nullptr && mount->writable())
            {
                target = mount;
                target_path = std::move(held);
            }
            for (auto it = m_mounts.rbegin(); target == nullptr && it != m_mounts.rend(); ++it)
            {
                if (std::optional<std::string> held = path_in(*it, *location);
                    held.has_value() && it->mount->writable())
                {
                    target = it->mount.get();
                    target_path = std::move(*held);
                }
            }
            if (target != nullptr)
            {
                return finish(target->write(target_path, data, size, reason));
            }
        }
        if (!location->prefix.empty())
        {
            reason = "no writable mount holds the prefix " + location->prefix;
            return finish(false);
        }

        // No writable mount: the working-directory fallback reads use.
        return finish(write_native(path));
    }

    bool vfs::write_text_file(const std::filesystem::path& path, std::string_view text, std::string* error)
    {
        return write_file(path, text.data(), text.size(), error);
    }

    std::vector<std::string> vfs::list_directory(const std::filesystem::path& path) const
    {
        std::vector<std::string> names;
        const bool root = path.empty() || path == ".";
        if (!root && is_native(path))
        {
            os::list_files(path, names);
        }
        else
        {
            const std::optional<virtual_location> location =
                root ? std::optional<virtual_location>{virtual_location{}} : mount_relative(path);
            if (!location.has_value())
            {
                return names;
            }
            {
                std::shared_lock lock{m_mutex};
                for (const mount_entry& entry : m_mounts)
                {
                    std::optional<std::string> held;
                    if (root)
                    {
                        if (entry.prefix.empty())
                        {
                            held = std::string{};
                        }
                    }
                    else
                    {
                        held = path_in(entry, *location);
                    }
                    if (!held.has_value())
                    {
                        continue;
                    }
                    // What the mounts below list, less what this one removes, then what it holds.
                    std::erase_if(names,
                                  [&](const std::string& name)
                                  { return entry.mount->removes(held->empty() ? name : *held + "/" + name); });
                    entry.mount->list(*held, names);
                }
            }
            if (names.empty() && location->prefix.empty())
            {
                os::list_files(root ? std::filesystem::path{"."} : path, names);
            }
        }
        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        return names;
    }

    bool vfs::remove_file(const std::filesystem::path& path, std::string* error)
    {
        std::string reason;
        bool ok = false;
        if (is_native(path))
        {
            ok = os::remove_file(path, &reason);
        }
        else if (const std::optional<virtual_location> location = mount_relative(path); !location.has_value())
        {
            reason = "path escapes the mount";
        }
        else
        {
            bool held_by_mount = false;
            {
                std::shared_lock lock{m_mutex};
                if (auto [mount, held] = find_locked(*location); mount != nullptr)
                {
                    held_by_mount = true;
                    ok = mount->remove(held, reason);
                }
            }
            if (!held_by_mount)
            {
                if (location->prefix.empty())
                {
                    ok = os::remove_file(path, &reason);
                }
                else
                {
                    reason = "no mount holds " + os::generic_path_to_utf8(path);
                }
            }
        }
        if (!ok && error != nullptr)
        {
            *error = reason;
        }
        return ok;
    }

    std::optional<std::string> vfs::virtual_path(const std::filesystem::path& native) const
    {
        const std::string target = canonical_form(native);
        std::shared_lock lock{m_mutex};
        for (auto it = m_mounts.rbegin(); it != m_mounts.rend(); ++it)
        {
            const std::filesystem::path root = it->mount->native_path(std::string{});
            if (root.empty())
            {
                continue;
            }
            std::string prefix = canonical_form(root);
            while (!prefix.empty() && prefix.back() == '/')
            {
                prefix.pop_back();
            }
            if (target.size() <= prefix.size() + 1 || target.compare(0, prefix.size(), prefix) != 0 ||
                target[prefix.size()] != '/')
            {
                continue;
            }
            const std::string relative = target.substr(prefix.size() + 1);
            const virtual_location location{it->prefix, relative};
            // Under that path a read looks in the higher mounts first, and finds nothing past one that removes it.
            for (auto higher = m_mounts.rbegin(); higher != it; ++higher)
            {
                if (std::optional<std::string> held = path_in(*higher, location);
                    held.has_value() && (higher->mount->exists(*held) || higher->mount->removes(*held)))
                {
                    return std::nullopt;
                }
            }
            return location.prefix.empty() ? location.relative : location.prefix + ":/" + location.relative;
        }
        return std::nullopt;
    }

    std::optional<std::filesystem::file_time_type> vfs::last_write_time(const std::filesystem::path& path) const
    {
        return dispatch(
            path,
            [](const vfs_mount& mount, const std::string& relative) { return mount.last_write_time(relative); },
            [](const std::filesystem::path& native) { return os::last_write_time(native); });
    }

    vfs& default_vfs()
    {
        static vfs instance;
        return instance;
    }
} // namespace core
