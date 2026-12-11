// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_binding.hpp
 * @brief View models and the bindings that keep a UI document's widgets in
 *        step with them.
 *
 * A document instance takes one root view model (@c ui_instance::set_view_model,
 * Lua's @c ui:set_view_model): an object of fields, reached by name and,
 * through nested objects, by dotted paths (@c "settings.volume"). In C++ it
 * is an object of a type registered with the reflection registry
 * (@ref reflected_view_model, @ref make_view_model), whose owner calls
 * @ref ui_view_model::notify after it changes a field; in Lua a table made
 * by @c ui.view_model{...}, whose writes notify by themselves.
 *
 * A widget's @c bind entries (@c rendering_engine::ui::widget_binding)
 * name the properties the model drives: its @c text, its @c value, whether
 * it is @c visible or @c disabled, and a @c class added while a flag is
 * true; a list view's @c items, or a container's rows, one per element of
 * a collection (@ref ui_view_model::count), built from a template and kept
 * by a key field, each row's bindings reading its own element. Once a
 * frame, before the document is laid out, a document whose
 * model notified since the last update reads every bound path again and
 * applies what it holds (@c ui_document_state::update_bindings), through
 * the binding's converter: a format string, a text key shown in the
 * current locale, a flag inverted. A two-way binding writes back: a slider
 * moved, a toggle clicked, a dropdown chosen or a text field typed in sets
 * its path. A path the model lacks, or holds a value of another kind than
 * the property takes, is logged once, naming the document and the widget.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <typeindex>
#include <variant>
#include <vector>

#include <core/export.hpp>
#include <runtime/reflection.hpp>

namespace runtime
{
    /** @brief A value a view model holds for a binding: nothing, a flag, a number or text. */
    using ui_value = std::variant<std::monostate, bool, double, std::string>;

    /** @brief @p value as text: a number in its shortest form, a flag as @c true or @c false. */
    ALPHA_API std::string ui_value_text(const ui_value& value);

    /**
     * @brief @p value through the format string @p format: each @c {} is the
     *        value as text, and @c {:.Nf} (or @c {:d}) a number with N
     *        decimals (or none). Text outside the braces stays.
     */
    ALPHA_API std::string format_ui_value(std::string_view format, const ui_value& value);

    /** @brief The root of what a UI document's bindings read and write (see the file comment). */
    class ALPHA_API ui_view_model
    {
    public:
        ui_view_model() = default;
        virtual ~ui_view_model();
        ui_view_model(const ui_view_model&) = delete;
        ui_view_model& operator=(const ui_view_model&) = delete;

        /** @brief The value at @p path; nothing for a path the model lacks or a value no binding takes. */
        virtual std::optional<ui_value> get(std::string_view path) const = 0;

        /** @brief Writes @p value at @p path, notifying; false for a path the model lacks or a value it refuses. */
        virtual bool set(std::string_view path, const ui_value& value) = 0;

        /**
         * @brief How many elements the collection at @p path holds, each
         *        reached as @c "<path>.<n>" counted from 1; nothing where
         *        the path holds no collection (the default: a model of no
         *        collections).
         */
        virtual std::optional<std::size_t> count(std::string_view path) const;

        /**
         * @brief The names of the fields of the object at @p path (the model
         *        itself for an empty path), in the order the model keeps
         *        them, as a tool lists them to bind: each a value a binding
         *        reads, an object reached through it, or a collection, whose
         *        elements are named by their number; empty where the path
         *        holds no object, and by default (a model that does not list
         *        its fields).
         */
        virtual std::vector<std::string> fields(std::string_view path = {}) const;

        /** @brief Tells the bound documents a field changed: they read their paths again before the next frame. */
        void notify(std::string_view field = {});

        /** @brief Advances with every @ref notify. */
        std::uint64_t revision() const noexcept
        {
            return m_revision;
        }

    private:
        std::uint64_t m_revision{1};
    };

    /**
     * @brief A view model over an object of a registered type: its fields by
     *        name, an object field's own by a dotted path. A flag, an
     *        integer, a number or text reads as a @ref ui_value; an integer
     *        written takes the number rounded.
     */
    class ALPHA_API reflected_view_model : public ui_view_model
    {
    public:
        /** @brief Over @p object, of the registered @p type, which outlives the view model. */
        reflected_view_model(void* object, const type_info& type);

        std::optional<ui_value> get(std::string_view path) const override;
        bool set(std::string_view path, const ui_value& value) override;
        std::vector<std::string> fields(std::string_view path = {}) const override;

    private:
        void* m_object;
        const type_info* m_type;
    };

    /**
     * @brief A view model over @p object: of the object type registered as
     *        @p type_name, or, without a name, of the component or behaviour
     *        type registered for @c T (an object type is found by name
     *        alone, since several may share a C++ type); null when no such
     *        type is registered for @c T.
     */
    template<typename T>
    std::shared_ptr<reflected_view_model> make_view_model(T& object, std::string_view type_name = {})
    {
        const type_registry& registry = default_type_registry();
        const type_info* type =
            type_name.empty() ? registry.find(std::type_index{typeid(T)}) : registry.find(type_name);
        if (type == nullptr || type->type != std::type_index{typeid(T)})
        {
            return nullptr;
        }
        return std::make_shared<reflected_view_model>(&object, *type);
    }
} // namespace runtime
