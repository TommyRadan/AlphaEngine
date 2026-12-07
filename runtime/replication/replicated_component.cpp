// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/replication/replicated_component.hpp>

std::vector<std::string> runtime::replicated_component::property_names() const
{
    std::vector<std::string> names;
    std::string current;
    for (const char c : properties)
    {
        if (c == ',' || c == ' ' || c == '\t' || c == '\n')
        {
            if (!current.empty())
            {
                names.push_back(std::move(current));
                current.clear();
            }
            continue;
        }
        current.push_back(c);
    }
    if (!current.empty())
    {
        names.push_back(std::move(current));
    }
    if (names.empty())
    {
        names = {"position", "rotation"};
    }
    return names;
}

std::string_view runtime::replication_authority_name(replication_authority value) noexcept
{
    switch (value)
    {
    case replication_authority::owner:
        return "owner";
    case replication_authority::predicted:
        return "predicted";
    case replication_authority::server:
        break;
    }
    return "server";
}
