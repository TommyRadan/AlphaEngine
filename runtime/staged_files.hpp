// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file staged_files.hpp
 * @brief Replaces a set of files all or nothing: each new file written
 *        beside its target, each target kept aside while the new one takes
 *        its place, and every step undone when one fails.
 *
 * A bake (runtime/lighting_bake.hpp) writes its lightmap pages this way, so
 * a failure leaves the pages a scene names as they were. @ref stage writes
 * each new file as @c <target>.new; @ref swap moves each existing target to
 * @c <target>.old and the new file into its place; @ref put_back undoes
 * whatever was done, file by file, by what it knows of each target; and
 * @ref commit removes the files kept aside once the change is final. An
 * object destroyed before @ref commit puts back what it did, so an exception
 * thrown between @ref swap and @ref commit leaves the targets as they were.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <core/export.hpp>

namespace runtime
{
    /** @brief A set of files replaced all or nothing; see the file comment. */
    class ALPHA_API staged_files
    {
    public:
        staged_files() = default;
        /** @brief Puts back (@ref put_back) what was not committed. */
        ~staged_files();
        staged_files(const staged_files&) = delete;
        staged_files& operator=(const staged_files&) = delete;

        /**
         * @brief Writes @p contents[i] as @p targets[i] followed by @c .new;
         *        false, with every file it wrote removed (a partly written one
         *        too) and the reason in @p error, when one cannot be written.
         *        The spans are as long as each other. What an earlier call
         *        staged or swapped and nothing committed is put back first;
         *        when that fails, false with that failure in @p error, and
         *        nothing is written.
         */
        bool stage(std::span<const std::filesystem::path> targets,
                   std::span<const std::vector<std::byte>> contents,
                   std::string& error);

        /**
         * @brief Moves each staged target that exists aside as @c .old and its
         *        new file into its place; false, with everything put back
         *        (@ref put_back) and the reason in @p error, when a move fails.
         *        A target already moved, or not staged, is left as it is, so
         *        a second call changes nothing.
         */
        bool swap(std::string& error);

        /**
         * @brief Undoes what @ref stage and @ref swap did: removes every new
         *        file, in place or not, and moves every kept target back.
         *        False, with each file that could not be put back named in
         *        @p error, when a step fails; a target whose earlier file
         *        could not be moved back names the @c .old file that holds
         *        it, which a later @ref swap of the same target replaces.
         */
        bool put_back(std::string& error);

        /** @brief Removes the targets kept aside: the replacement is final. */
        void commit();

        /** @brief The targets staged that had no file before @ref swap (whose new files are new names). */
        std::vector<std::filesystem::path> created() const;

    private:
        struct entry
        {
            std::filesystem::path target;
            bool staged{false};
            bool kept_aside{false};
            bool in_place{false};
        };

        std::vector<entry> m_entries;
    };
} // namespace runtime
