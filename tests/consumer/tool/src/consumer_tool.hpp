// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file consumer_tool.hpp
 * @brief The consumer tool's registration (see ../CMakeLists.txt): what the tool's executable calls from the public
 *        API's side, so its main() includes no engine header outside <alpha/...>.
 */

#pragma once

namespace app
{
    class application;
}

namespace consumer
{
    /** @brief Registers the consumer tool with @p application, before its @c run. */
    void add_tool(app::application& application);

    /** @brief Checks the tool's device-free logic; true when every check holds. */
    bool self_test();
} // namespace consumer
