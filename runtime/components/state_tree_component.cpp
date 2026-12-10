// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ai"

#include <runtime/components/state_tree_component.hpp>

#include <stdexcept>
#include <utility>

#include <core/log.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace runtime
{
    state_tree_component::state_tree_component(std::shared_ptr<const assets::state_tree> tree)
    {
        set_tree(std::move(tree));
    }

    state_tree_component::~state_tree_component()
    {
        stop();
    }

    state_tree_component& state_tree_component::operator=(state_tree_component&& other) noexcept
    {
        if (this != &other)
        {
            stop();
            m_pending = std::move(other.m_pending);
            m_tree = std::move(other.m_tree);
            m_reference = std::move(other.m_reference);
            m_instance = std::move(other.m_instance);
            m_owner = other.m_owner;
            m_enabled = other.m_enabled;
        }
        return *this;
    }

    void state_tree_component::on_attach(node& owner)
    {
        m_owner = owner.handle();
    }

    void state_tree_component::on_destroy()
    {
        stop();
        m_owner = {};
    }

    void state_tree_component::on_active_changed(node&, bool active)
    {
        if (!active)
        {
            stop();
        }
    }

    void state_tree_component::set_tree(std::shared_ptr<const assets::state_tree> tree, std::string reference)
    {
        if (m_instance && m_instance->busy())
        {
            m_pending = std::make_unique<pending_tree>(pending_tree{std::move(tree), std::move(reference)});
            return;
        }
        replace_tree(std::move(tree), std::move(reference));
    }

    void state_tree_component::replace_tree(std::shared_ptr<const assets::state_tree> tree, std::string reference)
    {
        stop();
        // A task the stop stopped may have set a tree of its own, which is the later wish.
        while (m_pending)
        {
            const std::unique_ptr<pending_tree> pending = std::move(m_pending);
            tree = pending->tree;
            reference = pending->reference;
            stop();
        }
        // Made first: a tree that cannot run throws with the component as it was.
        std::unique_ptr<ai::state_tree_instance> made =
            tree && !tree->states.empty() ? std::make_unique<ai::state_tree_instance>(tree) : nullptr;
        m_tree = std::move(tree);
        m_reference = std::move(reference);
        m_instance = std::move(made);
    }

    void state_tree_component::apply_pending()
    {
        if (m_pending && !(m_instance && m_instance->busy()))
        {
            const std::unique_ptr<pending_tree> pending = std::move(m_pending);
            try
            {
                replace_tree(pending->tree, pending->reference);
            }
            catch (const std::invalid_argument& error)
            {
                node* owner = m_owner.get();
                LOG_ERR("state tree of '%s': the tree set while it ticked cannot run: %s",
                        owner != nullptr ? owner->name().c_str() : "?",
                        error.what());
            }
        }
    }

    void state_tree_component::set_enabled(bool enabled)
    {
        if (m_enabled && !enabled)
        {
            stop();
        }
        m_enabled = enabled;
    }

    void state_tree_component::send_event(std::string name)
    {
        if (m_instance)
        {
            m_instance->send_event(std::move(name));
        }
    }

    void state_tree_component::tick(node& owner, float delta_seconds)
    {
        if (m_enabled && m_instance)
        {
            m_instance->tick(owner, services_of(owner), delta_seconds);
        }
        apply_pending();
    }

    void state_tree_component::stop()
    {
        node* owner = m_owner.get();
        if (m_instance && owner != nullptr)
        {
            m_instance->stop(*owner, services_of(*owner));
        }
    }

    void tick_state_trees(scene_manager& scenes, float delta_seconds)
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each<state_tree_component>(
                [delta_seconds](node& owner, state_tree_component& tree)
                {
                    if (owner.is_effective_active() && !owner.is_destroy_pending())
                    {
                        tree.tick(owner, delta_seconds);
                    }
                });
        }
    }
} // namespace runtime
