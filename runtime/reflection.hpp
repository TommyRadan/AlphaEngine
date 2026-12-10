// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file reflection.hpp
 * @brief Registration by stable name of the component, behaviour and data
 *        types a scene is made of, with the fields that describe them.
 *
 * The component store keys its pools by @ref runtime::component_type_id,
 * which is not stable across runs, builds or compilers, so anything that has to name a type
 * outside the running process — a scene file, a prefab, an inspector
 * panel — goes through this registry instead. Each registered type has a
 * stable name, a factory and an ordered list of fields; each field has a
 * name, a @ref field_kind and a getter / setter pair over a type-erased
 * object, so a tool can read and write it without knowing the C++ type,
 * and a native copy, so @c scene::clone copies it without going through
 * its data form (a mesh is shared, not looked up again by name).
 *
 * Registration is explicit per type. A translation unit opens a block with
 * @ref REFLECT_TYPES and registers what it owns through the builder:
 * @code
 * REFLECT_TYPES()
 * {
 *     registry.register_component<light_component>("light")
 *         .field("intensity", get_intensity, set_intensity)
 *         .field("color", get_color, set_color).color();
 *     registry.register_behavior<orbiting_sun>("orbiting_sun");
 * }
 * @endcode
 * A type that defines @c static @c void @c reflect(type_builder<T>&) has it
 * called at registration, which is how a behaviour marks its tuned fields
 * from inside the class (private members included):
 * @code
 * static void reflect(runtime::type_builder<orbiting_sun>& type)
 * {
 *     type.field("speed", &orbiting_sun::m_speed);
 * }
 * @endcode
 *
 * Three categories share the registry and the field model:
 * - **components** — a type the node stores through @c add_component; the
 *   entry can find it on a node and attach a configured one;
 * - **behaviours** — a @ref runtime::behavior subclass, attached through a
 *   @c behavior_component and looked up by its dynamic type;
 * - **objects** — plain data that a field of another type holds by value
 *   (@ref field_kind::object), such as a material description.
 *
 * The engine's own types (the built-in components and @c lua_behavior)
 * are registered when @ref default_type_registry is first used; a
 * @ref REFLECT_TYPES block registers at static-initialisation time.
 * Everything else runs on the main thread; the registry is not
 * synchronised.
 */

#pragma once

#include <cassert>
#include <concepts>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <core/string_id.hpp>
#include <core/type_key.hpp>
#include <runtime/behavior.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>

namespace runtime
{
    /** @brief What a field holds, and how a file or a tool presents it. */
    enum class field_kind : uint8_t
    {
        boolean,     /**< @c bool. */
        integer,     /**< Any integral type, carried as @c int64_t. */
        number,      /**< @c float or @c double, carried as @c float. */
        vec2,        /**< @c core::math::vec2. */
        vec3,        /**< @c core::math::vec3. */
        vec4,        /**< @c core::math::vec4. */
        quat,        /**< @c core::math::quat, written as (w, x, y, z). */
        color,       /**< A @c vec3 (RGB) or @c vec4 (RGBA) colour, linear floats. */
        string,      /**< @c std::string. */
        string_id,   /**< @c core::string_id, carried as its text. */
        enumeration, /**< An enum, carried as @c int64_t and written by the names in @ref field_info::enumerators. */
        asset_ref, /**< A string naming an asset: a VFS path or an asset-cache key (see @ref field_info::asset_type). */
        object,    /**< A registered object type held by value (see @ref object_value). */
        vec3_list, /**< A @c std::vector of @c core::math::vec3 (a convex hull's points, say). */
        handle,    /**< State with no data form (an imported skeleton): copied by a clone, never saved or shown. */
        dvec3,     /**< @c core::math::dvec3: a world position, written at a double's precision. */
    };

    /** @brief The lower-case name of @p kind, for logs and tools. */
    ALPHA_API const char* field_kind_name(field_kind kind) noexcept;

    struct field_entry;

    /**
     * @brief A snapshot of a registered object type: its name and the value
     *        of each of its fields, in the type's field order.
     *
     * What a @ref field_kind::object field reads and writes. An empty
     * @ref type means "none" (a component with no material, say).
     */
    struct object_value
    {
        std::string type;
        std::vector<field_entry> fields;

        bool empty() const noexcept
        {
            return type.empty();
        }
    };

    /**
     * @brief The value of one field, in the representation every field of a
     *        kind shares.
     *
     * @c bool for @ref field_kind::boolean; @c int64_t for integer and
     * enumeration fields; @c float for numbers; the math types for vectors,
     * quaternions and colours; @c std::string for strings, string ids and
     * asset references; @ref object_value for objects; a vector of @c vec3
     * for @ref field_kind::vec3_list; @c dvec3 for @ref field_kind::dvec3.
     * A @ref field_kind::handle field has no value. A @c vec3 field takes a
     * @c dvec3 value narrowed, and a @c dvec3 field a @c vec3 widened.
     */
    using field_value = std::variant<bool,
                                     int64_t,
                                     float,
                                     core::math::vec2,
                                     core::math::vec3,
                                     core::math::vec4,
                                     core::math::quat,
                                     std::string,
                                     object_value,
                                     std::vector<core::math::vec3>,
                                     core::math::dvec3>;

    /** @brief One named value of an @ref object_value. */
    struct field_entry
    {
        std::string name;
        field_value value;
    };

    /** @brief The value of the field named @p name in @p object, or @c nullptr. */
    ALPHA_API const field_value* find_field(const object_value& object, std::string_view name) noexcept;

    /** @brief One named value of an enumeration field. */
    struct enum_entry
    {
        std::string name;
        int64_t value{0};
    };

    /**
     * @brief One field of a registered type: its name, kind and accessors.
     *
     * The accessors take the object type-erased — a pointer to the
     * component, the behaviour (its most-derived object) or the data object
     * — and convert through @ref field_value, so a caller never names the
     * C++ type. They may only be called on an object the field
     * @ref applies_to. A @ref field_kind::handle field has no @ref get or
     * @ref set, only @ref copy.
     */
    struct ALPHA_API field_info
    {
        std::string name;
        field_kind kind{field_kind::number};

        /** @brief Reads the field of @p object. */
        std::function<field_value(const void* object)> get;

        /**
         * @brief Writes @p value into the field of @p object; false when the
         *        value has the wrong type or cannot be applied (an asset that
         *        does not resolve, say).
         *
         * @p services are those of the engine whose scene the object is
         * being loaded into, or null when there is none (a scene no engine
         * created): what a setter that resolves an asset or builds an engine
         * object (a camera of the configured field of view, a script) works
         * through.
         */
        std::function<bool(void* object, const field_value& value, const engine_services* services)> set;

        /**
         * @brief Copies the field of @p from into @p to, both of the field's
         *        type, at its C++ type: what @c scene::clone uses. A field
         *        held as a shared resource (a mesh, a material, an audio
         *        clip) shares it rather than resolving its data form again.
         *        Null for a field built by hand (a scripted behaviour's
         *        property), which @ref type_info::copy copies through
         *        @ref get and @ref set. False when the setter refused.
         *        @p services are those of the scene @p to is made for, or
         *        null for none; they go to a setter that takes them, as
         *        @ref set's do.
         */
        std::function<bool(const void* from, void* to, const engine_services* services)> copy;

        /**
         * @brief Whether the field means anything for @p object; null for a
         *        field that always does. A light's range only applies to a
         *        point or spot light, say: a field that does not apply is
         *        neither saved nor shown.
         */
        std::function<bool(const void* object)> applies;

        /** @brief Enumeration fields: the named values. */
        std::vector<enum_entry> enumerators;

        /** @brief Asset-reference fields: what the reference names (@c "mesh", @c "texture", ...). */
        std::string asset_type;

        /**
         * @brief Whether the field may only be set before the component is
         *        attached: its setter rebuilds what the component owns (a
         *        camera of another projection, a mesh from another source),
         *        which an attached component has already registered with the
         *        renderer. A tool edits such a field on a live component by
         *        replacing the component with a copy (@ref type_info::copy)
         *        that takes the new value before it attaches, as the
         *        editor's inspector does, or shows it read-only; a scene
         *        load sets it before attaching.
         */
        bool construct_only{false};

        /** @brief Number fields: the value is an angle in radians, which a tool shows in degrees. */
        bool angle{false};

        /** @brief @ref applies, or true when the field has no predicate. */
        bool applies_to(const void* object) const
        {
            return !applies || applies(object);
        }

        /** @brief Whether the field has a value a file or a tool can read: false for a @ref field_kind::handle. */
        bool has_value() const noexcept
        {
            return kind != field_kind::handle;
        }

        /** @brief The enumerator named @p name, or @c nullptr. */
        const enum_entry* find_enumerator(std::string_view name) const noexcept;

        /** @brief The enumerator with value @p value, or @c nullptr. */
        const enum_entry* find_enumerator(int64_t value) const noexcept;
    };

    /** @brief Which kind of thing a registered type is; see the file notes. */
    enum class type_category : uint8_t
    {
        component,
        behavior,
        object,
    };

    /** @brief Everything the registry knows about one type. */
    struct ALPHA_API type_info
    {
        /** @brief The stable name files and tools refer to the type by. */
        std::string name;
        type_category category{type_category::component};
        /** @brief The C++ type; for lookups inside the running process only. */
        std::type_index type{typeid(void)};
        /** @brief The fields, in registration order (also the order a load applies them in). */
        std::vector<field_info> fields;

        /**
         * @brief Components and behaviours: whether a save game carries the
         *        fields of this type's objects on the nodes it saves
         *        (runtime/save_game.hpp); set with @ref type_builder::saved.
         */
        bool saved{false};

        /**
         * @brief The fields one object carries beyond the type's own — a
         *        scripted behaviour's declared properties, say — or null for
         *        a type whose fields are all in @ref fields.
         *
         * Asked after the type's own fields have been applied, since they can
         * decide what the object carries (a script path names the script
         * that declares the properties). A save writes them after the type's
         * fields and a load applies the ones it finds; one named like a type
         * field is ignored. Their accessors take the same object pointer.
         */
        std::function<std::vector<field_info>(const void* object)> instance_fields;

        /** @brief Components: this type's component on @p owner, or @c nullptr. */
        std::function<void*(node& owner)> find;

        /**
         * @brief Components: builds a component from the type's factory, hands
         *        it — not yet attached — to @p configure, and attaches it to
         *        @p owner unless @p configure returns false. True when the
         *        component was attached.
         */
        std::function<bool(node& owner, const std::function<bool(void* component)>& configure)> attach;

        /**
         * @brief Components: removes this type's component from @p owner
         *        (@c node::remove_component); nothing when it has none. Not
         *        callable during a walk of the owner's scene, as that is not:
         *        queue it through @c scene::defer there.
         */
        std::function<void(node& owner)> remove;

        /**
         * @brief Behaviours: a new instance from the type's factory, for a
         *        scene of the engine with @p services (null for none).
         */
        std::function<std::unique_ptr<behavior>(const engine_services* services)> create_behavior;

        /** @brief Objects: a new default instance. */
        std::function<std::shared_ptr<void>()> create;

        /**
         * @brief Why @p object cannot be written as data — a mesh built from a
         *        private in-memory upload, say — or an empty string when it
         *        can. Null for a type that can always be written. A scene
         *        save writes a placeholder for such an object instead.
         */
        std::function<std::string(const void* object)> placeholder_reason;

        /**
         * @brief What a save of @p object cannot capture exactly, or an empty
         *        string when it captures everything. Null for a type whose
         *        fields are the whole story. A scene save logs it as a
         *        warning and writes the fields anyway. @p services are those
         *        of the engine whose scene the object is saved from, or null
         *        for none.
         */
        std::function<std::string(const void* object, const engine_services* services)> lossy_reason;

        /**
         * @brief Components: why @p object cannot be copied — what it draws
         *        was built in code, say — or an empty string when it can.
         *        Null for a type that can always be copied. @c scene::clone
         *        leaves such a component off the copy, with a warning.
         */
        std::function<std::string(const void* object)> uncopyable_reason;

        /** @brief The field named @p field_name, or @c nullptr. */
        const field_info* find_field(std::string_view field_name) const noexcept;

        /**
         * @brief @ref instance_fields of @p object, less any named like one of
         *        the type's own fields; empty for a type without them.
         */
        std::vector<field_info> extra_fields(const void* object) const;

        /**
         * @brief The @ref extra_fields of an object @p value describes: those
         *        of a new object of the type (@ref create) once the fields of
         *        the type's own that @p value carries are applied to it, with
         *        no services; empty for a type without @ref instance_fields.
         *        What a reader of an @ref object_value with fields beyond its
         *        type's (a scene load, a script's table) reads the rest of it
         *        by.
         */
        std::vector<field_info> extra_fields_of(const object_value& value) const;

        /**
         * @brief Reads every field that applies to @p object, its
         *        @ref extra_fields included, into an @ref object_value named
         *        after this type.
         */
        object_value snapshot(const void* object) const;

        /**
         * @brief Writes the fields @p value carries into @p object, in this
         *        type's field order and then its @ref extra_fields, skipping
         *        the ones @p object does not have or that do not apply. False
         *        when a setter refused. @p services go to every setter (see
         *        @ref field_info::set).
         */
        bool apply(void* object, const object_value& value, const engine_services* services) const;

        /**
         * @brief Copies every field of @p from that applies into @p to (both
         *        of this type), in field order, through each field's
         *        @ref field_info::copy, then the @ref extra_fields @p to has
         *        once its own are in, from @p from's of the same name. False
         *        when a setter refused. @p services are those of the scene
         *        @p to is made for, or null for none (see
         *        @ref field_info::copy).
         */
        bool copy(const void* from, void* to, const engine_services* services) const;
    };

    namespace reflection_detail
    {
        template<typename V>
        inline constexpr bool unsupported_field_type = false;

        // The kind a field of C++ type V gets unless the builder says
        // otherwise (color and asset_ref are always chosen explicitly).
        template<typename V>
        constexpr field_kind kind_of() noexcept
        {
            if constexpr (std::is_same_v<V, bool>)
            {
                return field_kind::boolean;
            }
            else if constexpr (std::is_enum_v<V>)
            {
                return field_kind::enumeration;
            }
            else if constexpr (std::is_integral_v<V>)
            {
                return field_kind::integer;
            }
            else if constexpr (std::is_floating_point_v<V>)
            {
                return field_kind::number;
            }
            else if constexpr (std::is_same_v<V, core::math::vec2>)
            {
                return field_kind::vec2;
            }
            else if constexpr (std::is_same_v<V, core::math::vec3>)
            {
                return field_kind::vec3;
            }
            else if constexpr (std::is_same_v<V, core::math::dvec3>)
            {
                return field_kind::dvec3;
            }
            else if constexpr (std::is_same_v<V, core::math::vec4>)
            {
                return field_kind::vec4;
            }
            else if constexpr (std::is_same_v<V, core::math::quat>)
            {
                return field_kind::quat;
            }
            else if constexpr (std::is_same_v<V, std::string>)
            {
                return field_kind::string;
            }
            else if constexpr (std::is_same_v<V, core::string_id>)
            {
                return field_kind::string_id;
            }
            else if constexpr (std::is_same_v<V, object_value>)
            {
                return field_kind::object;
            }
            else if constexpr (std::is_same_v<V, std::vector<core::math::vec3>>)
            {
                return field_kind::vec3_list;
            }
            else
            {
                static_assert(unsupported_field_type<V>, "runtime::type_builder: unsupported field type");
                return field_kind::number;
            }
        }

        template<typename V>
        field_value to_value(const V& value)
        {
            if constexpr (std::is_same_v<V, bool>)
            {
                return field_value{std::in_place_type<bool>, value};
            }
            else if constexpr (std::is_enum_v<V> || std::is_integral_v<V>)
            {
                return field_value{std::in_place_type<int64_t>, static_cast<int64_t>(value)};
            }
            else if constexpr (std::is_floating_point_v<V>)
            {
                return field_value{std::in_place_type<float>, static_cast<float>(value)};
            }
            else if constexpr (std::is_same_v<V, core::string_id>)
            {
                return field_value{std::in_place_type<std::string>, std::string{value.view()}};
            }
            else
            {
                return field_value{std::in_place_type<V>, value};
            }
        }

        template<typename V>
        bool from_value(const field_value& value, V& out)
        {
            if constexpr (std::is_same_v<V, bool>)
            {
                if (const bool* flag = std::get_if<bool>(&value))
                {
                    out = *flag;
                    return true;
                }
                return false;
            }
            else if constexpr (std::is_enum_v<V>)
            {
                if (const int64_t* number = std::get_if<int64_t>(&value))
                {
                    out = static_cast<V>(*number);
                    return true;
                }
                return false;
            }
            else if constexpr (std::is_integral_v<V>)
            {
                const int64_t* number = std::get_if<int64_t>(&value);
                if (number == nullptr || !std::in_range<V>(*number))
                {
                    return false;
                }
                out = static_cast<V>(*number);
                return true;
            }
            else if constexpr (std::is_floating_point_v<V>)
            {
                if (const float* number = std::get_if<float>(&value))
                {
                    out = static_cast<V>(*number);
                    return true;
                }
                if (const int64_t* number = std::get_if<int64_t>(&value))
                {
                    out = static_cast<V>(*number);
                    return true;
                }
                return false;
            }
            else if constexpr (std::is_same_v<V, core::math::vec3>)
            {
                // A colour may arrive with or without its alpha.
                if (const auto* xyz = std::get_if<core::math::vec3>(&value))
                {
                    out = *xyz;
                    return true;
                }
                if (const auto* xyzw = std::get_if<core::math::vec4>(&value))
                {
                    out = core::math::vec3{xyzw->x, xyzw->y, xyzw->z};
                    return true;
                }
                if (const auto* wide = std::get_if<core::math::dvec3>(&value))
                {
                    out = core::math::vec3{*wide};
                    return true;
                }
                return false;
            }
            else if constexpr (std::is_same_v<V, core::math::dvec3>)
            {
                if (const auto* wide = std::get_if<core::math::dvec3>(&value))
                {
                    out = *wide;
                    return true;
                }
                if (const auto* xyz = std::get_if<core::math::vec3>(&value))
                {
                    out = *xyz;
                    return true;
                }
                return false;
            }
            else if constexpr (std::is_same_v<V, core::math::vec4>)
            {
                if (const auto* xyzw = std::get_if<core::math::vec4>(&value))
                {
                    out = *xyzw;
                    return true;
                }
                if (const auto* xyz = std::get_if<core::math::vec3>(&value))
                {
                    out = core::math::vec4{*xyz, 1.0f};
                    return true;
                }
                return false;
            }
            else if constexpr (std::is_same_v<V, core::string_id>)
            {
                if (const std::string* text = std::get_if<std::string>(&value))
                {
                    out = core::string_id{*text};
                    return true;
                }
                return false;
            }
            else
            {
                if (const V* same = std::get_if<V>(&value))
                {
                    out = *same;
                    return true;
                }
                return false;
            }
        }
    } // namespace reflection_detail

    /**
     * @brief Fluent registration of one type's fields; handed out by the
     *        @ref type_registry register_* calls and to a type's own
     *        @c reflect function.
     *
     * The modifiers (@ref color, @ref asset, @ref enumerators,
     * @ref construct_only, @ref angle, @ref when) apply to the field added last.
     */
    template<typename T>
    struct type_builder
    {
        explicit type_builder(type_info& info) noexcept : m_info{&info} {}

        /** @brief A field over the data member @p member (of @c T or a base of it). */
        template<typename V, typename Owner>
        type_builder& field(std::string name, V Owner::*member)
        {
            static_assert(std::is_base_of_v<Owner, T>, "runtime::type_builder::field: not a member of this type");
            static_assert(!std::is_function_v<V>, "runtime::type_builder::field: pass accessors for a member function");
            field_info& added = add(std::move(name), reflection_detail::kind_of<V>());
            added.get = [member](const void* object)
            { return reflection_detail::to_value<V>(static_cast<const T*>(object)->*member); };
            added.set = [member](void* object, const field_value& value, const engine_services*)
            { return reflection_detail::from_value<V>(value, static_cast<T*>(object)->*member); };
            added.copy = [member](const void* from, void* to, const engine_services*)
            {
                static_cast<T*>(to)->*member = static_cast<const T*>(from)->*member;
                return true;
            };
            return *this;
        }

        /**
         * @brief A field read by @p get — @c V(const T&) — and written by
         *        @p set — @c void(T&, V) or @c bool(T&, V), false refusing
         *        the value. Either may be a member function pointer
         *        (@c &rigidbody_component::mass,
         *        @c &rigidbody_component::set_mass). A setter that needs the
         *        engine — to resolve an asset, say — takes the services as a
         *        third parameter, @c bool(T&, V, @c const @c engine_services*)
         *        (see @ref field_info::set).
         */
        template<typename Get, typename Set>
            requires std::invocable<Get&, const T&>
        type_builder& field(std::string name, Get get, Set set)
        {
            using value_type = std::remove_cvref_t<std::invoke_result_t<Get&, const T&>>;
            field_info& added = add(std::move(name), reflection_detail::kind_of<value_type>());
            added.get = [get](const void* object)
            { return reflection_detail::to_value<value_type>(std::invoke(get, *static_cast<const T*>(object))); };
            added.set = [set](void* object, const field_value& value, const engine_services* services)
            {
                value_type converted{};
                if (!reflection_detail::from_value<value_type>(value, converted))
                {
                    return false;
                }
                return assign<value_type>(set, *static_cast<T*>(object), std::move(converted), services);
            };
            added.copy = native_copy<value_type>(get, set);
            return *this;
        }

        /**
         * @brief A field held at a C++ type with no field kind of its own — a
         *        shared resource such as a mesh — that a file and a tool see
         *        through its data form.
         *
         * @p get — @c N(const T&) — reads the held value and @p set —
         * @c void(T&, N) or @c bool(T&, N) — writes one; @p to_data — @c V(const N&),
         * @c V a type with a field kind — gives its data form (a mesh's
         * asset key), and @p from_data — @c std::optional<N>(const V&), or
         * @c std::optional<N>(const V&, @c const @c engine_services*) for one
         * that needs the engine — resolves one, @c std::nullopt refusing it.
         * @p set may take the services too, as for the accessor form. A clone
         * copies the held value itself, so it never resolves the data form
         * again.
         */
        template<typename Get, typename Set, typename ToData, typename FromData>
            requires std::invocable<Get&, const T&>
        type_builder& field(std::string name, Get get, Set set, ToData to_data, FromData from_data)
        {
            using native_type = std::remove_cvref_t<std::invoke_result_t<Get&, const T&>>;
            using value_type = std::remove_cvref_t<std::invoke_result_t<ToData&, const native_type&>>;
            field_info& added = add(std::move(name), reflection_detail::kind_of<value_type>());
            added.get = [get, to_data](const void* object)
            {
                return reflection_detail::to_value<value_type>(
                    std::invoke(to_data, std::invoke(get, *static_cast<const T*>(object))));
            };
            added.set = [set, from_data](void* object, const field_value& value, const engine_services* services)
            {
                value_type converted{};
                if (!reflection_detail::from_value<value_type>(value, converted))
                {
                    return false;
                }
                std::optional<native_type> resolved;
                if constexpr (std::invocable<const FromData&, const value_type&, const engine_services*>)
                {
                    resolved = std::invoke(from_data, converted, services);
                }
                else
                {
                    resolved = std::invoke(from_data, converted);
                }
                if (!resolved.has_value())
                {
                    return false;
                }
                return assign<native_type>(set, *static_cast<T*>(object), std::move(*resolved), services);
            };
            added.copy = native_copy<native_type>(get, set);
            return *this;
        }

        /**
         * @brief A @ref field_kind::handle field: state read by @p get —
         *        @c N(const T&) — and written by @p set — @c void(T&, N) or
         *        @c bool(T&, N) — that has no data form, so a clone copies it
         *        and a file or a tool never sees it.
         */
        template<typename Get, typename Set>
            requires std::invocable<Get&, const T&>
        type_builder& handle(std::string name, Get get, Set set)
        {
            using native_type = std::remove_cvref_t<std::invoke_result_t<Get&, const T&>>;
            field_info& added = add(std::move(name), field_kind::handle);
            added.copy = native_copy<native_type>(get, set);
            return *this;
        }

        /** @brief Marks the last field (a @c vec3 or @c vec4) as a colour. */
        type_builder& color()
        {
            field_info& target = last();
            assert((target.kind == field_kind::vec3 || target.kind == field_kind::vec4) &&
                   "runtime::type_builder::color: the field is not a vec3 / vec4");
            target.kind = field_kind::color;
            return *this;
        }

        /** @brief Marks the last field (a @c std::string) as a reference to an asset of @p asset_type. */
        type_builder& asset(std::string asset_type)
        {
            field_info& target = last();
            assert(target.kind == field_kind::string && "runtime::type_builder::asset: the field is not a string");
            target.kind = field_kind::asset_ref;
            target.asset_type = std::move(asset_type);
            return *this;
        }

        /** @brief Names the values of the last field (an enum). */
        type_builder& enumerators(std::vector<enum_entry> values)
        {
            field_info& target = last();
            assert(target.kind == field_kind::enumeration && "runtime::type_builder::enumerators: not an enum field");
            target.enumerators = std::move(values);
            return *this;
        }

        /** @brief Marks the last field as settable only before attachment (see @ref field_info::construct_only). */
        type_builder& construct_only()
        {
            last().construct_only = true;
            return *this;
        }

        /** @brief Marks the last field (a number) as an angle in radians (see @ref field_info::angle). */
        type_builder& angle()
        {
            field_info& target = last();
            assert(target.kind == field_kind::number && "runtime::type_builder::angle: the field is not a number");
            target.angle = true;
            return *this;
        }

        /** @brief Makes the last field apply only where @p predicate — @c bool(const T&) — holds. */
        template<typename Predicate>
        type_builder& when(Predicate predicate)
        {
            last().applies = [predicate](const void* object) { return predicate(*static_cast<const T*>(object)); };
            return *this;
        }

        /** @brief Sets the type's @ref type_info::placeholder_reason from @p reason — @c std::string(const T&). */
        template<typename Reason>
        type_builder& placeholder_reason(Reason reason)
        {
            m_info->placeholder_reason = [reason](const void* object) -> std::string
            { return reason(*static_cast<const T*>(object)); };
            return *this;
        }

        /**
         * @brief Sets the type's @ref type_info::instance_fields from
         *        @p fields — @c std::vector<field_info>(const T&).
         */
        template<typename Fields>
        type_builder& instance_fields(Fields fields)
        {
            m_info->instance_fields = [fields](const void* object) -> std::vector<field_info>
            { return fields(*static_cast<const T*>(object)); };
            return *this;
        }

        /**
         * @brief Sets the type's @ref type_info::lossy_reason from @p reason —
         *        @c std::string(const T&), or
         *        @c std::string(const T&, const @c engine_services*) for one
         *        that needs the engine.
         */
        template<typename Reason>
        type_builder& lossy_reason(Reason reason)
        {
            m_info->lossy_reason = [reason](const void* object, const engine_services* services) -> std::string
            {
                if constexpr (std::invocable<Reason&, const T&, const engine_services*>)
                {
                    return reason(*static_cast<const T*>(object), services);
                }
                else
                {
                    (void)services;
                    return reason(*static_cast<const T*>(object));
                }
            };
            return *this;
        }

        /** @brief Sets the type's @ref type_info::uncopyable_reason from @p reason — @c std::string(const T&). */
        template<typename Reason>
        type_builder& uncopyable_reason(Reason reason)
        {
            m_info->uncopyable_reason = [reason](const void* object) -> std::string
            { return reason(*static_cast<const T*>(object)); };
            return *this;
        }

        /**
         * @brief Opts the type into save games: a save carries the fields of
         *        its objects on every node a @c save_component marks, as a
         *        difference against the level (runtime/save_game.hpp).
         */
        type_builder& saved()
        {
            m_info->saved = true;
            return *this;
        }

        /** @brief The entry being built. */
        const type_info& info() const noexcept
        {
            return *m_info;
        }

    private:
        // Calls @p set — void(T&, V) or bool(T&, V), either optionally
        // taking the services third — and says whether it took the value.
        template<typename V, typename Set>
        static bool assign(const Set& set, T& target, V value, const engine_services* services)
        {
            if constexpr (std::invocable<const Set&, T&, V, const engine_services*>)
            {
                if constexpr (std::is_same_v<std::invoke_result_t<const Set&, T&, V, const engine_services*>, bool>)
                {
                    return std::invoke(set, target, std::move(value), services);
                }
                else
                {
                    std::invoke(set, target, std::move(value), services);
                    return true;
                }
            }
            else if constexpr (std::is_same_v<std::invoke_result_t<const Set&, T&, V>, bool>)
            {
                (void)services;
                return std::invoke(set, target, std::move(value));
            }
            else
            {
                (void)services;
                std::invoke(set, target, std::move(value));
                return true;
            }
        }

        // A field_info::copy that hands @p set what @p get reads, at their own type V.
        template<typename V, typename Get, typename Set>
        static std::function<bool(const void*, void*, const engine_services*)> native_copy(Get get, Set set)
        {
            return [get, set](const void* from, void* to, const engine_services* services)
            {
                V value = std::invoke(get, *static_cast<const T*>(from));
                return assign<V>(set, *static_cast<T*>(to), std::move(value), services);
            };
        }

        field_info& add(std::string name, field_kind kind)
        {
            field_info added;
            added.name = std::move(name);
            added.kind = kind;
            m_info->fields.push_back(std::move(added));
            return m_info->fields.back();
        }

        field_info& last()
        {
            assert(!m_info->fields.empty() && "runtime::type_builder: no field to modify yet");
            return m_info->fields.back();
        }

        type_info* m_info;
    };

    /**
     * @brief Every registered type, by stable name (and, for components and
     *        behaviours, by C++ type within this process).
     *
     * The process-wide instance is @ref default_type_registry. A second
     * registration under a name already taken is rejected with an error and
     * leaves the first in place.
     */
    struct ALPHA_API type_registry
    {
        type_registry() = default;
        type_registry(const type_registry&) = delete;
        type_registry& operator=(const type_registry&) = delete;

        /** @brief Registers component @c C, built by value-initialisation. */
        template<typename C>
        type_builder<C> register_component(std::string name)
        {
            return register_component<C>(std::move(name), [] { return C{}; });
        }

        /**
         * @brief Registers component @c C, built by @p factory — @c C(), or
         *        @c C(const @c engine_services*) for one that needs the engine
         *        of the scene it is made for (@ref services_of the owner).
         */
        template<typename C, typename Factory>
        type_builder<C> register_component(std::string name, Factory factory)
        {
            // Names the type's component id from the binary that registers
            // it, so the id's std::type_index outlives any module library
            // that uses the type later (runtime::component_type_info).
            component_type_id<C>();
            type_info& info = add(std::move(name), type_category::component, std::type_index{typeid(C)});
            info.find = [](node& owner) -> void* { return owner.get_component<C>(); };
            info.attach = [factory](node& owner, const std::function<bool(void*)>& configure)
            {
                C value = make_component<C>(factory, owner);
                if (configure && !configure(&value))
                {
                    return false;
                }
                return owner.add_component<C>(std::move(value)) != nullptr;
            };
            info.remove = [](node& owner) { owner.remove_component<C>(); };
            return finish<C>(info);
        }

        /** @brief Registers behaviour @c B, built by its default constructor. */
        template<typename B>
        type_builder<B> register_behavior(std::string name)
        {
            return register_behavior<B>(std::move(name), [] { return std::make_unique<B>(); });
        }

        /**
         * @brief Registers behaviour @c B, built by @p factory —
         *        @c std::unique_ptr<B>(), or
         *        @c std::unique_ptr<B>(const @c engine_services*) for one that
         *        needs the engine of the scene it is made for (see
         *        @ref type_info::create_behavior).
         */
        template<typename B, typename Factory>
        type_builder<B> register_behavior(std::string name, Factory factory)
        {
            static_assert(std::is_base_of_v<behavior, B>,
                          "runtime::type_registry: B must derive from runtime::behavior");
            type_info& info = add(std::move(name), type_category::behavior, std::type_index{typeid(B)});
            info.create_behavior = [factory](const engine_services* services) -> std::unique_ptr<behavior>
            {
                if constexpr (std::invocable<Factory&, const engine_services*>)
                {
                    return factory(services);
                }
                else
                {
                    (void)services;
                    return factory();
                }
            };
            return finish<B>(info);
        }

        /** @brief Registers the data type @c T as an object type, built by value-initialisation. */
        template<typename T>
        type_builder<T> register_object(std::string name)
        {
            type_info& info = add(std::move(name), type_category::object, std::type_index{typeid(T)});
            info.create = []() -> std::shared_ptr<void> { return std::make_shared<T>(); };
            return finish<T>(info);
        }

        /** @brief The type registered as @p name, or @c nullptr. */
        const type_info* find(std::string_view name) const noexcept;

        /**
         * @brief The component or behaviour type registered for @p type, or
         *        @c nullptr. Found by the type's @ref core::type_key, so a
         *        type registered from one binary is found from another.
         */
        const type_info* find(std::type_index type) const noexcept;

        /**
         * @brief Removes the type registered as @p name, as the types a module
         *        library registered are before the library is unloaded (their
         *        accessors are its code). False when no type has the name.
         *        Every pointer to its @ref type_info dangles from then on.
         */
        bool unregister(std::string_view name);

        /** @brief Every registered type, in registration order. */
        std::vector<const type_info*> types() const;

    private:
        type_info& add(std::string name, type_category category, std::type_index type);

        template<typename C, typename Factory>
        static C make_component(const Factory& factory, const node& owner)
        {
            if constexpr (std::invocable<const Factory&, const engine_services*>)
            {
                return factory(services_of(owner));
            }
            else
            {
                (void)owner;
                return factory();
            }
        }

        template<typename T>
        type_builder<T> finish(type_info& info)
        {
            type_builder<T> builder{info};
            if constexpr (requires(type_builder<T>& b) { T::reflect(b); })
            {
                T::reflect(builder);
            }
            return builder;
        }

        std::vector<std::unique_ptr<type_info>> m_types;
        std::map<std::string, type_info*, std::less<>> m_by_name;
        std::unordered_map<core::type_key, type_info*> m_by_type;
        // Entries whose name was already taken: kept alive so their builder
        // has somewhere to write, but never found.
        std::vector<std::unique_ptr<type_info>> m_rejected;
    };

    /** @brief The process-wide registry that scene files and tools read. */
    ALPHA_API type_registry& default_type_registry();

    /** @brief A registration function, as @ref REFLECT_TYPES declares one. */
    using type_registration = void (*)(type_registry& registry);

    /** @brief Runs @p registration against @ref default_type_registry; returns true (for a static initialiser). */
    ALPHA_API bool add_type_registration(type_registration registration);
} // namespace runtime

/**
 * @brief Opens the registration block of a translation unit: the body that
 *        follows runs once, at static-initialisation time, with
 *        @c registry naming the @ref runtime::default_type_registry. One per
 *        translation unit.
 *
 * For a translation unit compiled into the executable itself, such as a
 * game module: the linker leaves out an object of a static library that
 * nothing references, and the block with it. An engine library registers
 * its types through @ref runtime::default_type_registry instead.
 */
#define REFLECT_TYPES()                                                                                                \
    static void reflect_types(runtime::type_registry& registry);                                                       \
    [[maybe_unused]] static const bool reflect_types_registered = runtime::add_type_registration(&reflect_types);      \
    static void reflect_types([[maybe_unused]] runtime::type_registry& registry)
