// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/behavior.hpp>

#include <stdexcept>

#include <core/log.hpp>
#include <runtime/engine_services.hpp>

const runtime::engine_services& runtime::behavior::services() const
{
    const engine_services* found = services_of(owner());
    if (found == nullptr)
    {
        LOG_FTL("behavior::services() called on a node whose scene has no engine services");
        throw std::logic_error{"behavior::services() called on a node whose scene has no engine services"};
    }
    return *found;
}
