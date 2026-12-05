// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/lightmap.hpp>

namespace assets
{
    bool is_lightmap_path(const std::filesystem::path& path)
    {
        return has_compound_extension(path, ".lightmap.ktx2");
    }
} // namespace assets
