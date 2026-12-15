// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_screens.hpp>

#include <utility>

#include <core/input.hpp>
#include <core/log.hpp>
#include <core/string_id.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/ui_pointer.hpp>

namespace runtime
{
    ui_screens::~ui_screens()
    {
        detach();
    }

    void ui_screens::attach(scene& target, ui_pointer* pointer, core::input* input, std::string font)
    {
        detach();
        m_scene = &target;
        m_pointer = pointer;
        m_input = input;
        m_font = std::move(font);
    }

    void ui_screens::detach()
    {
        while (pop())
        {
        }
        if (m_pointer != nullptr)
        {
            m_pointer->set_document_filter({});
        }
        m_scene = nullptr;
        m_pointer = nullptr;
        m_input = nullptr;
    }

    std::shared_ptr<ui_instance> ui_screens::push(const rendering_engine::ui::document& doc, bool modal)
    {
        if (m_scene == nullptr)
        {
            return nullptr;
        }
        const std::string name = "ui_screen_" + std::to_string(++m_pushed);
        node& root = m_scene->create_node(core::string_id{name});
        ui_instantiate_options options;
        options.font = m_font;
        auto instance = std::make_shared<ui_instance>(instantiate_ui(*m_scene, &root, doc, options));
        screen pushed;
        pushed.instance = instance;
        pushed.root = root.handle();
        pushed.modal = modal;
        if (modal)
        {
            // The focus the widgets under it had is put away until it goes, and the game's actions with it.
            if (m_pointer != nullptr)
            {
                pushed.restore_focus = m_pointer->focused();
                pushed.restore_panel = m_pointer->active_panel();
                m_pointer->focus(node_handle{});
            }
            if (m_input != nullptr)
            {
                pushed.context = name;
                m_input->push_context(core::input_context{
                    name,
                    {"ui_up", "ui_down", "ui_left", "ui_right", "ui_next", "ui_previous", "ui_submit", "ui_cancel"},
                    {},
                    true});
            }
        }
        m_screens.push_back(std::move(pushed));
        steer();
        return instance;
    }

    std::shared_ptr<ui_instance> ui_screens::push_file(const std::string& path, bool modal, std::string& error)
    {
        const std::optional<rendering_engine::ui::document> doc = load_ui_document(path, error);
        if (!doc)
        {
            return nullptr;
        }
        return push(*doc, modal);
    }

    bool ui_screens::pop()
    {
        if (m_screens.empty())
        {
            return false;
        }
        screen popped = std::move(m_screens.back());
        m_screens.pop_back();
        if (popped.instance != nullptr && popped.instance->document != nullptr)
        {
            popped.instance->document->closed = true;
        }
        if (m_input != nullptr && !popped.context.empty())
        {
            m_input->remove_context(popped.context);
        }
        steer();
        if (popped.modal && m_pointer != nullptr)
        {
            m_pointer->restore_focus(popped.restore_focus, popped.restore_panel);
        }
        if (node* root = popped.root.get(); root != nullptr && m_scene != nullptr)
        {
            m_scene->destroy_node(*root);
        }
        return true;
    }

    std::shared_ptr<ui_instance> ui_screens::top() const
    {
        return m_screens.empty() ? nullptr : m_screens.back().instance;
    }

    bool ui_screens::accepts(const ui_document_state& document) const
    {
        if (document.closed)
        {
            return false;
        }
        std::size_t first = m_screens.size();
        for (std::size_t index = m_screens.size(); index > 0; --index)
        {
            if (m_screens[index - 1].modal)
            {
                first = index - 1;
                break;
            }
        }
        if (first == m_screens.size())
        {
            return true;
        }
        for (std::size_t index = first; index < m_screens.size(); ++index)
        {
            if (m_screens[index].instance != nullptr && m_screens[index].instance->document.get() == &document)
            {
                return true;
            }
        }
        return false;
    }

    void ui_screens::steer()
    {
        if (m_pointer != nullptr)
        {
            m_pointer->set_document_filter([this](const ui_document_state& document) { return accepts(document); });
        }
    }
} // namespace runtime
