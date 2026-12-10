// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_ui.cpp
 * @brief Registers the UI components a UI document is built with.
 *
 * - @c "ui_document": the live UI tree of the documents instantiated under
 *   its node, their widgets' classes, states and computed styles
 *   (runtime/components/ui_document_component.hpp); registered so it has a
 *   name, built in code by @c runtime::instantiate_ui, so a scene file
 *   saves it as a placeholder and a clone leaves it off.
 */

#include <runtime/components/component_types_areas.hpp>

#include <string>

#include <runtime/components/ui_document_component.hpp>
#include <runtime/reflection.hpp>

void runtime::register_ui_component_types(type_registry& registry)
{
    registry.register_component<runtime::ui_document_component>("ui_document")
        .placeholder_reason([](const runtime::ui_document_component& c) -> std::string
                            { return !c.documents.empty() ? "a UI document's live tree is built in code" : ""; })
        .uncopyable_reason([](const runtime::ui_document_component& c) -> std::string
                           { return !c.documents.empty() ? "a UI document's live tree cannot be copied" : ""; });
}
