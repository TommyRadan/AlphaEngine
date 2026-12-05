// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/reflection_capture.hpp>

namespace assets
{
    bool is_reflection_capture_path(const std::filesystem::path& path)
    {
        return has_compound_extension(path, ".probe.ktx2");
    }
} // namespace assets
