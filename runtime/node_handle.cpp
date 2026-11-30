// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/node_handle.hpp>

#include <vector>

namespace runtime
{
    namespace
    {
        struct registry_entry
        {
            node* target{nullptr};
            std::uint32_t generation{0};
        };

        struct registry
        {
            std::vector<registry_entry> entries;
            std::vector<std::uint32_t> free_slots;
            std::size_t live{0};
        };

        registry& the_registry()
        {
            static registry instance;
            return instance;
        }
    } // namespace

    node* node_handle::get() const noexcept
    {
        const registry& table = the_registry();
        if (slot >= table.entries.size())
        {
            return nullptr;
        }
        const registry_entry& entry = table.entries[slot];
        return entry.generation == generation ? entry.target : nullptr;
    }

    namespace node_registry
    {
        node_handle acquire(node& target)
        {
            registry& table = the_registry();
            std::uint32_t slot = 0;
            if (!table.free_slots.empty())
            {
                slot = table.free_slots.back();
                table.free_slots.pop_back();
            }
            else
            {
                slot = static_cast<std::uint32_t>(table.entries.size());
                table.entries.emplace_back();
            }
            registry_entry& entry = table.entries[slot];
            entry.target = &target;
            ++table.live;
            return node_handle{slot, entry.generation};
        }

        void release(const node_handle& handle) noexcept
        {
            registry& table = the_registry();
            if (handle.slot >= table.entries.size())
            {
                return;
            }
            registry_entry& entry = table.entries[handle.slot];
            if (entry.generation != handle.generation || entry.target == nullptr)
            {
                return;
            }
            entry.target = nullptr;
            ++entry.generation;
            --table.live;
            // A slot whose generation has run out is retired rather than
            // reused, so a wrapped generation can never match a stale handle.
            if (entry.generation != std::numeric_limits<std::uint32_t>::max())
            {
                table.free_slots.push_back(handle.slot);
            }
        }

        std::size_t live_count() noexcept
        {
            return the_registry().live;
        }
    } // namespace node_registry
} // namespace runtime
