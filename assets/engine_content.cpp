// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/engine_content.hpp>

#include <system_error>

#include <core/os/os.hpp>

namespace assets
{
    std::filesystem::path find_engine_content(const std::filesystem::path& executable_directory)
    {
        std::error_code ec;
        if (!executable_directory.empty())
        {
            std::filesystem::path beside = executable_directory / std::filesystem::path{engine_content_directory};
            if (std::filesystem::is_directory(beside, ec))
            {
                return beside;
            }
        }
#if defined(ALPHAENGINE_ENGINE_CONTENT_SOURCE_DIR)
        std::filesystem::path source = core::os::utf8_path(ALPHAENGINE_ENGINE_CONTENT_SOURCE_DIR);
        if (std::filesystem::is_directory(source, ec))
        {
            return source;
        }
#endif
        return {};
    }
} // namespace assets
