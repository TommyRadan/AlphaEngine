// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_agent_component.hpp
 * @brief The mark on a node a crowd agent was promoted to.
 */

#pragma once

#include <runtime/crowd/crowd_world.hpp>

namespace runtime
{
    /**
     * @brief Names the crowd agent its node stands for while the agent is
     *        promoted (runtime/crowd/crowd_world.hpp): the crowd adds it as
     *        it promotes the agent, takes the agent's place and velocity
     *        from the node every update, and destroys the node as it demotes
     *        the agent. Gameplay reads it to know a node is a crowd's. Not
     *        registered: a scene file never holds one, since the crowd makes
     *        the node.
     */
    struct crowd_agent_component
    {
        crowd::agent_handle agent;
    };
} // namespace runtime
