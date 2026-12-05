// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/staged_files.hpp>

#include <system_error>

#include <core/os/os.hpp>

namespace runtime
{
    namespace
    {
        std::filesystem::path beside(const std::filesystem::path& file, const char* suffix)
        {
            std::filesystem::path other = file;
            other += suffix;
            return other;
        }
    } // namespace

    bool staged_files::stage(std::span<const std::filesystem::path> targets,
                             std::span<const std::vector<std::byte>> contents,
                             std::string& error)
    {
        m_entries.clear();
        for (std::size_t i = 0; i < targets.size() && i < contents.size(); ++i)
        {
            m_entries.push_back(entry{targets[i]});
            std::string write_error;
            if (!core::os::write_file(beside(targets[i], ".new"), contents[i].data(), contents[i].size(), &write_error))
            {
                std::string ignored;
                put_back(ignored);
                error = "could not write " + core::os::path_to_utf8(beside(targets[i], ".new")) + ": " + write_error;
                return false;
            }
            m_entries.back().staged = true;
        }
        return true;
    }

    bool staged_files::swap(std::string& error)
    {
        for (entry& file : m_entries)
        {
            std::error_code failed;
            if (std::filesystem::exists(file.target, failed))
            {
                std::filesystem::rename(file.target, beside(file.target, ".old"), failed);
                if (!failed)
                {
                    file.kept_aside = true;
                }
            }
            if (!failed)
            {
                std::filesystem::rename(beside(file.target, ".new"), file.target, failed);
                if (!failed)
                {
                    file.in_place = true;
                }
            }
            if (failed)
            {
                error = "could not put " + core::os::path_to_utf8(file.target) + " in place: " + failed.message();
                std::string undo_error;
                if (!put_back(undo_error))
                {
                    error += "; " + undo_error;
                }
                return false;
            }
        }
        return true;
    }

    bool staged_files::put_back(std::string& error)
    {
        std::string failures;
        const auto failed = [&](const std::filesystem::path& file, const std::error_code& code)
        {
            failures += failures.empty() ? "could not put back " : ", ";
            failures += core::os::path_to_utf8(file) + " (" + code.message() + ")";
        };
        for (entry& file : m_entries)
        {
            std::error_code code;
            if (file.staged && !file.in_place)
            {
                std::filesystem::remove(beside(file.target, ".new"), code);
                if (code)
                {
                    failed(beside(file.target, ".new"), code);
                }
            }
            if (file.in_place)
            {
                // The new file holds the target's name: the kept file takes
                // it back, or, where there was none, the name goes.
                if (file.kept_aside)
                {
                    std::filesystem::rename(beside(file.target, ".old"), file.target, code);
                }
                else
                {
                    std::filesystem::remove(file.target, code);
                }
            }
            else if (file.kept_aside)
            {
                std::filesystem::rename(beside(file.target, ".old"), file.target, code);
            }
            if (code)
            {
                failed(file.target, code);
            }
            file = entry{file.target};
        }
        error = failures;
        return failures.empty();
    }

    void staged_files::commit()
    {
        for (entry& file : m_entries)
        {
            std::error_code ignored;
            if (file.kept_aside)
            {
                std::filesystem::remove(beside(file.target, ".old"), ignored);
            }
        }
        m_entries.clear();
    }

    std::vector<std::filesystem::path> staged_files::created() const
    {
        std::vector<std::filesystem::path> fresh;
        for (const entry& file : m_entries)
        {
            if (file.in_place && !file.kept_aside)
            {
                fresh.push_back(file.target);
            }
        }
        return fresh;
    }
} // namespace runtime
