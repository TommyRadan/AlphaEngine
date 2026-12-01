// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/prefab_edits.hpp>

#include <optional>
#include <utility>
#include <vector>

#include <core/math/trs.hpp>
#include <core/os/os.hpp>
#include <editor/scene_commands.hpp>
#include <runtime/components/prefab_instance_component.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_serializer.hpp>

namespace editor
{
    namespace
    {
        std::string name_of(const runtime::node& target)
        {
            return target.name().empty() ? std::string{"node"} : std::string{target.name().view()};
        }

        // Several commands as one: applied in order, reverted in reverse. Its
        // parts are applied when it is made.
        class compound_command final : public command
        {
        public:
            compound_command(std::string label, std::vector<std::unique_ptr<command>> parts)
                : m_label{std::move(label)}, m_parts{std::move(parts)}
            {
            }

            ~compound_command() override
            {
                // The later parts go first, as the history drops commands.
                while (!m_parts.empty())
                {
                    m_parts.pop_back();
                }
            }

            compound_command(const compound_command&) = delete;
            compound_command& operator=(const compound_command&) = delete;
            compound_command(compound_command&&) = delete;
            compound_command& operator=(compound_command&&) = delete;

            std::string label() const override
            {
                return m_label;
            }

            bool apply() override
            {
                for (const std::unique_ptr<command>& part : m_parts)
                {
                    if (!part->apply())
                    {
                        return false;
                    }
                }
                return true;
            }

            bool revert() override
            {
                for (auto part = m_parts.rbegin(); part != m_parts.rend(); ++part)
                {
                    if (!(*part)->revert())
                    {
                        return false;
                    }
                }
                return true;
            }

        private:
            std::string m_label;
            std::vector<std::unique_ptr<command>> m_parts;
        };

        // Puts @p replacement, which stands last under @p original's parent,
        // where @p original stands, and @p original in the trash: the swap
        // as one command, already applied.
        std::unique_ptr<command>
        swap_in(std::string label, runtime::node& original, runtime::node& replacement, runtime::node& trash)
        {
            runtime::node& parent = *original.parent();
            parent.insert(replacement, original.sibling_index());
            std::vector<std::unique_ptr<command>> parts;
            parts.push_back(make_create_command(replacement, trash));
            std::unique_ptr<command> removal = make_delete_command(original, trash);
            removal->apply();
            parts.push_back(std::move(removal));
            return std::make_unique<compound_command>(std::move(label), std::move(parts));
        }

        // Every node of @p root's subtree, @p root first.
        void collect(runtime::node& root, std::vector<runtime::node*>& nodes)
        {
            nodes.push_back(&root);
            for (runtime::node* child : root.children())
            {
                collect(*child, nodes);
            }
        }

        // Writes a prefab file and the document an instance compares itself
        // against; the redo and undo of an apply.
        class prefab_file_command final : public command
        {
        public:
            prefab_file_command(runtime::node& root,
                                std::string reference,
                                runtime::scene_document before,
                                runtime::scene_document after)
                : m_root{root.handle()}, m_label{"Apply " + name_of(root) + " to its prefab"},
                  m_reference{std::move(reference)}, m_before{std::move(before)}, m_after{std::move(after)}
            {
            }

            std::string label() const override
            {
                return m_label;
            }

            bool apply() override
            {
                return write(m_after);
            }

            bool revert() override
            {
                return write(m_before);
            }

        private:
            bool write(const runtime::scene_document& document)
            {
                if (!document.write(core::os::utf8_path(m_reference)))
                {
                    return false;
                }
                if (runtime::node* root = m_root.get(); root != nullptr)
                {
                    if (auto* link = root->get_component<runtime::prefab_instance_component>(); link != nullptr)
                    {
                        link->prefab = document;
                    }
                }
                return true;
            }

            runtime::node_handle m_root;
            std::string m_label;
            std::string m_reference;
            runtime::scene_document m_before;
            runtime::scene_document m_after;
        };

        // The local pose the root of @p document has, built in @p scratch and
        // destroyed again.
        std::optional<core::math::trs> root_pose(const runtime::scene_document& document, runtime::node& scratch)
        {
            const std::vector<runtime::node*> built = runtime::instantiate(document, scratch);
            if (built.empty())
            {
                return std::nullopt;
            }
            const core::math::trs pose = pose_of(*built.front());
            for (runtime::node* node : built)
            {
                scratch.scene()->destroy_node(*node);
            }
            return pose;
        }
    } // namespace

    runtime::node* prefab_instance_root(runtime::node& target) noexcept
    {
        for (runtime::node* at = &target; at != nullptr; at = at->parent())
        {
            if (at->get_component<runtime::prefab_instance_component>() != nullptr)
            {
                return at;
            }
        }
        return nullptr;
    }

    std::string prefab_reference(runtime::node& root)
    {
        const auto* link = root.get_component<runtime::prefab_instance_component>();
        return link != nullptr ? link->reference : std::string{};
    }

    std::unique_ptr<command> make_prefab(runtime::node& target,
                                         const std::filesystem::path& path,
                                         runtime::node& trash,
                                         runtime::node*& instance,
                                         std::string& error)
    {
        if (target.parent() == nullptr || target.scene() == nullptr)
        {
            error = "only a node of a scene can become a prefab";
            return nullptr;
        }
        if (!runtime::save_subtree(target).write(path, &error))
        {
            return nullptr;
        }
        instance = runtime::instantiate_prefab(core::os::path_to_utf8(path), *target.parent());
        if (instance == nullptr)
        {
            error = "the prefab " + core::os::path_to_utf8(path) + " cannot be read back";
            return nullptr;
        }
        return swap_in("Make " + name_of(target) + " a prefab", target, *instance, trash);
    }

    std::unique_ptr<command> apply_prefab(runtime::node& root, runtime::node& trash, std::string& error)
    {
        const auto* link = root.get_component<runtime::prefab_instance_component>();
        runtime::scene* scratch_scene = trash.scene();
        if (link == nullptr || scratch_scene == nullptr)
        {
            error = "'" + name_of(root) + "' is not the root of a prefab instance";
            return nullptr;
        }
        const std::string reference = link->reference;
        const runtime::scene_document before = link->prefab;

        // The instance as it stands, unlinked: a copy without the prefab links
        // saves as plain nodes, overrides applied, rather than as a prefab entry.
        runtime::node& copy = scratch_scene->clone(root, &trash);
        std::vector<runtime::node*> nodes;
        collect(copy, nodes);
        for (runtime::node* node : nodes)
        {
            node->remove_component<runtime::prefab_instance_component>();
            node->remove_component<runtime::prefab_node_component>();
        }
        // The prefab keeps its own root pose: where an instance stands is the instance's.
        if (const std::optional<core::math::trs> pose = root_pose(before, trash); pose.has_value())
        {
            set_pose(copy, *pose);
        }
        const runtime::scene_document saved = runtime::save_subtree(copy);
        scratch_scene->destroy_node(copy);
        // Read back as a load would read it, so the instance compares itself
        // against the document every later instance is made from.
        const std::optional<runtime::scene_document> after = runtime::scene_document::parse(saved.to_string(), &error);
        if (!after.has_value())
        {
            return nullptr;
        }

        auto edit = std::make_unique<prefab_file_command>(root, reference, before, *after);
        if (!edit->apply())
        {
            error = "the prefab " + reference + " cannot be written";
            return nullptr;
        }
        return edit;
    }

    std::unique_ptr<command>
    revert_prefab(runtime::node& root, runtime::node& trash, runtime::node*& instance, std::string& error)
    {
        const std::string reference = prefab_reference(root);
        if (reference.empty() || root.parent() == nullptr)
        {
            error = "'" + name_of(root) + "' is not the root of a prefab instance";
            return nullptr;
        }
        instance = runtime::instantiate_prefab(reference, *root.parent());
        if (instance == nullptr)
        {
            error = "the prefab " + reference + " cannot be read";
            return nullptr;
        }
        // Where the instance stands is its own, not the prefab's.
        set_pose(*instance, pose_of(root));
        return swap_in("Revert " + name_of(root) + " to its prefab", root, *instance, trash);
    }

    std::unique_ptr<command> place_prefab(const std::string& reference,
                                          runtime::node& parent,
                                          runtime::node& trash,
                                          runtime::node*& instance,
                                          std::string& error)
    {
        instance = runtime::instantiate_prefab(reference, parent);
        if (instance == nullptr)
        {
            error = "the prefab " + reference + " cannot be read";
            return nullptr;
        }
        return make_create_command(*instance, trash);
    }
} // namespace editor
