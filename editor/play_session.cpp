// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/play_session.hpp>

#include <algorithm>
#include <string>
#include <utility>

#include <core/log.hpp>
#include <editor/scene_commands.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace editor
{
    namespace
    {
        // Every node under @p parent, parents before children.
        void collect(runtime::node& parent, std::vector<runtime::node*>& nodes)
        {
            for (runtime::node* child : parent.children())
            {
                nodes.push_back(child);
                collect(*child, nodes);
            }
        }

        bool before(const runtime::node_handle& a, const runtime::node_handle& b) noexcept
        {
            return a.slot != b.slot ? a.slot < b.slot : a.generation < b.generation;
        }
    } // namespace

    bool play_session::start(runtime::scene_manager& scenes, const runtime::scene* editor_scene)
    {
        if (m_playing)
        {
            return false;
        }
        m_playing = true;
        m_active = &scenes.active_scene();

        runtime::scene& persistent = scenes.persistent_scene();
        std::vector<runtime::node*> nodes;
        collect(persistent.root, nodes);
        m_persistent.clear();
        m_persistent.reserve(nodes.size());
        for (runtime::node* node : nodes)
        {
            m_persistent.push_back(persistent_node{node->handle(), pose_of(*node), node->is_active()});
        }

        // Gathered first: loading the copies adds to the scene list.
        std::vector<runtime::scene*> edited;
        for (std::size_t i = 0; i < scenes.scene_count(); ++i)
        {
            runtime::scene& scene = scenes.scene_at(i);
            if (&scene != &persistent && &scene != editor_scene && scenes.is_enabled(scene))
            {
                edited.push_back(&scene);
            }
        }
        m_scenes.clear();
        for (runtime::scene* scene : edited)
        {
            const std::string name{scenes.name_of(*scene).view()};
            const runtime::scene_document snapshot = runtime::save_scene(*scene);
            scenes.set_enabled(*scene, false);
            const core::string_id copy_name{name + copy_suffix};
            runtime::scene& copy = scenes.load(copy_name, runtime::load_mode::additive);
            copy.set_source_path(scene->source_path());
            runtime::instantiate(snapshot, copy.root);
            if (scene == m_active)
            {
                scenes.set_active_scene(copy);
            }
            m_scenes.push_back(played_scene{scene, copy_name});
        }
        LOG_INF("editor: playing %zu scene(s)", m_scenes.size());
        return true;
    }

    bool play_session::stop(runtime::scene_manager& scenes)
    {
        if (!m_playing)
        {
            return false;
        }
        m_playing = false;

        for (const played_scene& played : m_scenes)
        {
            if (runtime::scene* copy = scenes.find(played.copy); copy != nullptr)
            {
                scenes.unload(*copy);
            }
            scenes.set_enabled(*played.edited, true);
        }
        if (m_active != nullptr)
        {
            scenes.set_active_scene(*m_active);
        }
        m_scenes.clear();

        // The persistent scene: the nodes made while playing go, the rest
        // stand where they stood.
        std::vector<runtime::node_handle> known;
        known.reserve(m_persistent.size());
        for (const persistent_node& recorded : m_persistent)
        {
            known.push_back(recorded.node);
        }
        std::sort(known.begin(), known.end(), before);
        runtime::scene& persistent = scenes.persistent_scene();
        std::vector<runtime::node*> nodes;
        collect(persistent.root, nodes);
        for (runtime::node* node : nodes)
        {
            const bool parent_known = node->parent() == &persistent.root ||
                                      std::binary_search(known.begin(), known.end(), node->parent()->handle(), before);
            if (parent_known && !std::binary_search(known.begin(), known.end(), node->handle(), before))
            {
                persistent.destroy_node(*node);
            }
        }
        std::size_t lost = 0;
        for (const persistent_node& recorded : m_persistent)
        {
            runtime::node* node = recorded.node.get();
            if (node == nullptr)
            {
                ++lost;
                continue;
            }
            set_pose(*node, recorded.pose);
            if (node->is_active() != recorded.active)
            {
                node->set_active(recorded.active);
            }
        }
        if (lost > 0)
        {
            LOG_WRN("editor: %zu node(s) of the persistent scene were destroyed while playing and stay gone", lost);
        }
        m_persistent.clear();
        m_active = nullptr;
        LOG_INF("editor: stopped playing");
        return true;
    }

    runtime::scene* play_session::copy_of(runtime::scene_manager& scenes, const runtime::scene& edited) const
    {
        for (const played_scene& played : m_scenes)
        {
            if (played.edited == &edited)
            {
                return scenes.find(played.copy);
            }
        }
        return nullptr;
    }

    bool play_session::is_copy(runtime::scene_manager& scenes, const runtime::scene& scene) const
    {
        for (const played_scene& played : m_scenes)
        {
            if (scenes.find(played.copy) == &scene)
            {
                return true;
            }
        }
        return false;
    }
} // namespace editor
