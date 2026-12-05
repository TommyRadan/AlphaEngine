// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ai"

#include <runtime/components/behavior_tree_component.hpp>

#include <stdexcept>
#include <utility>

#include <core/log.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace runtime
{
    behavior_tree_component::behavior_tree_component(std::shared_ptr<const assets::behavior_tree> tree)
    {
        set_tree(std::move(tree));
    }

    behavior_tree_component::~behavior_tree_component()
    {
        halt();
    }

    behavior_tree_component& behavior_tree_component::operator=(behavior_tree_component&& other) noexcept
    {
        if (this != &other)
        {
            halt();
            m_pending = std::move(other.m_pending);
            m_tree = std::move(other.m_tree);
            m_reference = std::move(other.m_reference);
            m_instance = std::move(other.m_instance);
            m_owner = other.m_owner;
            m_enabled = other.m_enabled;
        }
        return *this;
    }

    void behavior_tree_component::on_attach(node& owner)
    {
        m_owner = owner.handle();
    }

    void behavior_tree_component::on_destroy()
    {
        halt();
        m_owner = {};
    }

    void behavior_tree_component::on_active_changed(node&, bool active)
    {
        if (!active)
        {
            halt();
        }
    }

    void behavior_tree_component::set_tree(std::shared_ptr<const assets::behavior_tree> tree, std::string reference)
    {
        if (m_instance && m_instance->busy())
        {
            m_pending = std::make_unique<pending_tree>(pending_tree{std::move(tree), std::move(reference)});
            return;
        }
        replace_tree(std::move(tree), std::move(reference));
    }

    void behavior_tree_component::replace_tree(std::shared_ptr<const assets::behavior_tree> tree, std::string reference)
    {
        halt();
        // A task the halt stopped may have set a tree of its own, which is
        // the later wish.
        while (m_pending)
        {
            const std::unique_ptr<pending_tree> pending = std::move(m_pending);
            tree = pending->tree;
            reference = pending->reference;
            halt();
        }
        // Made first: a tree that cannot run throws with the component as it was.
        std::unique_ptr<ai::tree_instance> made =
            tree && !tree->nodes.empty() ? std::make_unique<ai::tree_instance>(tree) : nullptr;
        m_tree = std::move(tree);
        m_reference = std::move(reference);
        m_instance = std::move(made);
    }

    void behavior_tree_component::apply_pending()
    {
        if (m_pending && !(m_instance && m_instance->busy()))
        {
            const std::unique_ptr<pending_tree> pending = std::move(m_pending);
            // Thrown here, the error would leave the frame; the tree it had
            // stays, halted.
            try
            {
                replace_tree(pending->tree, pending->reference);
            }
            catch (const std::invalid_argument& error)
            {
                node* owner = m_owner.get();
                LOG_ERR("behaviour tree of '%s': the tree set while it ticked cannot run: %s",
                        owner != nullptr ? owner->name().c_str() : "?",
                        error.what());
            }
        }
    }

    void behavior_tree_component::set_enabled(bool enabled)
    {
        if (m_enabled && !enabled)
        {
            halt();
        }
        m_enabled = enabled;
    }

    void behavior_tree_component::tick(node& owner, float delta_seconds)
    {
        if (m_enabled && m_instance)
        {
            m_instance->tick(owner, services_of(owner), delta_seconds);
        }
        apply_pending();
    }

    void behavior_tree_component::halt()
    {
        node* owner = m_owner.get();
        if (m_instance && owner != nullptr)
        {
            m_instance->halt(*owner, services_of(*owner));
        }
    }

    void tick_behavior_trees(scene_manager& scenes, float delta_seconds)
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each<behavior_tree_component>(
                [delta_seconds](node& owner, behavior_tree_component& tree)
                {
                    if (owner.is_effective_active() && !owner.is_destroy_pending())
                    {
                        tree.tick(owner, delta_seconds);
                    }
                });
        }
    }
} // namespace runtime
