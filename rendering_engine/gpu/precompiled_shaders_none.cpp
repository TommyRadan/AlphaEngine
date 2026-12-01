// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file precompiled_shaders_none.cpp
 * @brief The empty table of precompiled shader variants, which a target
 *        that compiles every shader at run time links: the unit tests and
 *        @c alpha_shaderc itself.
 */

#include <rendering_engine/gpu/precompiled_shaders.hpp>

namespace rendering_engine::gpu::detail
{
    const precompiled_shader* precompiled_shaders(std::size_t& count)
    {
        count = 0;
        return nullptr;
    }
} // namespace rendering_engine::gpu::detail
