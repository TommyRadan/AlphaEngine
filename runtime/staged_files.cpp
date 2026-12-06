// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/staged_files.hpp>

#include <system_error>

#include <core/log.hpp>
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

    staged_files::~staged_files()
    {
        try
        {
            std::string failure;
            if (!put_back(failure))
            {
                LOG_WRN("staged files: %s", failure.c_str());
            }
        }
        catch (...)
        {
            // A destructor throws nothing; the targets stay as far as they
            // were put back.
            LOG_WRN("staged files: putting back the files not committed failed");
        }
    }

    bool staged_files::stage(std::span<const std::filesystem::path> targets,
                             std::span<const std::vector<std::byte>> contents,
                             std::string& error)
    {
        if (std::string earlier; !put_back(earlier))
        {
            error = earlier;
            return false;
        }
        m_entries.clear();
        m_entries.reserve(targets.size());
        for (std::size_t i = 0; i < targets.size() && i < contents.size(); ++i)
        {
            m_entries.push_back(entry{targets[i]});
            const std::filesystem::path fresh = beside(targets[i], ".new");
            std::string write_error;
            if (!core::os::write_file(fresh, contents[i].data(), contents[i].size(), &write_error))
            {
                error = "could not write " + core::os::path_to_utf8(fresh) + ": " + write_error;
                // A write that failed part way leaves what it wrote.
                std::error_code code;
                if (std::filesystem::is_regular_file(fresh, code))
                {
                    std::filesystem::remove(fresh, code);
                    if (code)
                    {
                        error += "; could not remove " + core::os::path_to_utf8(fresh) + " (" + code.message() + ")";
                    }
                }
                if (std::string undo_error; !put_back(undo_error))
                {
                    error += "; " + undo_error;
                }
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
            if (!file.staged || file.in_place || file.kept_aside)
            {
                continue;
            }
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
        const auto failed =
            [&](const std::filesystem::path& file, const std::error_code& code, const std::string& note = {})
        {
            failures += failures.empty() ? "could not put back " : ", ";
            failures += core::os::path_to_utf8(file) + " (" + code.message() + note + ")";
        };
        for (entry& file : m_entries)
        {
            if (file.staged && !file.in_place)
            {
                std::error_code code;
                std::filesystem::remove(beside(file.target, ".new"), code);
                if (code)
                {
                    failed(beside(file.target, ".new"), code);
                }
            }
            std::error_code code;
            if (file.kept_aside)
            {
                // The kept file takes the target's name back, over the new
                // file when that holds it.
                std::filesystem::rename(beside(file.target, ".old"), file.target, code);
                if (code)
                {
                    failed(file.target,
                           code,
                           "; its earlier file is " + core::os::path_to_utf8(beside(file.target, ".old")));
                }
            }
            else if (file.in_place)
            {
                // There was no file: the name goes.
                std::filesystem::remove(file.target, code);
                if (code)
                {
                    failed(file.target, code);
                }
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
