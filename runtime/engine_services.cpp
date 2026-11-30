// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/engine_services.hpp>

#include <runtime/node.hpp>
#include <runtime/scene.hpp>

const runtime::engine_services* runtime::services_of(const node& target) noexcept
{
    const runtime::scene* owner_scene = target.scene();
    return owner_scene != nullptr ? owner_scene->services() : nullptr;
}
