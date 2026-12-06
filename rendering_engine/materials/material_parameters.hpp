// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_parameters.hpp
 * @brief The declared per-material resources of a material template: its
 *        named parameters, its texture slots and its own keywords, how
 *        they are laid out, and the HLSL a template's shaders read them
 *        through.
 *
 * Plain data and pure functions, with no device: the template
 * (material_template.hpp) builds its per-material layout and its shader
 * defines from them, and every instance (material.hpp) owns the values,
 * written by name.
 *
 * @section material_parameters_shader The shader side
 *
 * A template that declares parameters or textures compiles its stages
 * with defines generated here, and its shaders read them only through
 * the macros of @c shaders/include/per_material.hlsli:
 *
 * @code
 * #include "include/per_material.hlsli"
 *
 * float4 tint = material_param(tint);                                          // a parameter by name
 * float4 albedo = material_texture_2d(albedo).Sample(material_sampler(albedo), uv); // a texture slot by name
 * #ifdef SCROLL                                                                // a template keyword
 * @endcode
 *
 * The macros are the stable contract, not the bindings behind them: an
 * instance's parameters are a std140 uniform block and its textures
 * separate texture / sampler bindings, in the bind group at the
 * template's per-material slot, or, where the template draws by index
 * (material_template.hpp, on a device with the bindless tier), its record
 * in the template's table (@ref material_record_size): the parameters,
 * then a texture and a sampler index of the bindless tables per slot. The
 * header redefines the macros for that, and a shader written against
 * them compiles unchanged. The parameter types are the ones whose offsets
 * agree between std140 and std430 for a struct of scalars and vectors, so
 * the same declared layout serves either.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    /** @brief The shader type of one parameter. */
    enum class material_parameter_type : uint8_t
    {
        float1, /**< @c float */
        float2, /**< @c float2 */
        float3, /**< @c float3 */
        float4, /**< @c float4 */
        int1,   /**< @c int */
        uint1,  /**< @c uint */
    };

    /** @brief The byte size of a @p type value. */
    ALPHA_API uint32_t material_parameter_size(material_parameter_type type);

    /** @brief The std140 (and std430) base alignment of a @p type member: a @c float3 aligns like a @c float4. */
    ALPHA_API uint32_t material_parameter_alignment(material_parameter_type type);

    /** @brief The HLSL spelling of @p type: @c "float4", @c "uint", ... */
    ALPHA_API const char* material_parameter_type_name(material_parameter_type type);

    /** @brief One parameter of a template, as the game declares it. */
    struct material_parameter
    {
        /** @brief The name the instance's setters and the shader's @c material_param address it by. */
        std::string name;

        material_parameter_type type{material_parameter_type::float4};

        /**
         * @brief The value a new instance starts with: the leading
         *        components for a float type, @c x converted for
         *        @c int1 / @c uint1.
         */
        core::math::vec4 default_value{0.0f, 0.0f, 0.0f, 0.0f};
    };

    /** @brief One sampled texture of a template. */
    struct material_texture_slot
    {
        /** @brief The name @c material::set_texture and the shader's @c material_texture_* address it by. */
        std::string name;

        /** @brief What the shader samples it as: @c d2 or @c cube. */
        gpu::texture_dimension dimension{gpu::texture_dimension::d2};

        /**
         * @brief A keyword set on the instance while a texture is bound
         *        to the slot, or empty: an engine keyword's define
         *        (@c "USE_ALBEDO_MAP") or one of the template's own
         *        keywords. The shader then samples the slot under an
         *        @c #ifdef instead of testing a flag per fragment; a slot
         *        with no texture binds the device's placeholder.
         */
        std::string keyword;
    };

    /** @brief A parameter with its place in the block. */
    struct material_parameter_member
    {
        std::string name;
        material_parameter_type type{material_parameter_type::float4};
        uint32_t offset{0};
        core::math::vec4 default_value{0.0f, 0.0f, 0.0f, 0.0f};
    };

    /** @brief The parameter block of a template: its members in declaration order and its size. */
    struct ALPHA_API material_parameter_layout
    {
        std::vector<material_parameter_member> members;

        /** @brief The block's byte size, rounded up to 16 as a uniform block is; 0 for no parameters. */
        uint32_t size{0};

        /** @brief The member named @p name, or null. */
        const material_parameter_member* find(std::string_view name) const;
    };

    /**
     * @brief Lays @p parameters out in declaration order by the std140 rules
     *        (each member at the next multiple of its base alignment), which
     *        is what the block @ref material_declaration_defines declares.
     */
    ALPHA_API material_parameter_layout layout_material_parameters(const std::vector<material_parameter>& parameters);

    /**
     * @brief The block's default values: @ref material_parameter_layout::size
     *        bytes with every member's default at its offset.
     */
    ALPHA_API std::vector<std::byte> material_parameter_defaults(const material_parameter_layout& layout);

    /** @brief The most texture slots a template may declare. */
    constexpr uint32_t max_material_texture_slots = 9;

    /** @brief The most keywords a template may declare of its own. */
    constexpr uint32_t max_template_keywords = 16;

    /** @brief The bit of the keyword mask where a template's own keywords start: the engine's take the 32 below it. */
    constexpr uint32_t first_template_keyword_bit = 32;

    /** @brief The keyword bit of a template's own keyword @p index (the engine's keywords take the low 32 bits). */
    constexpr uint64_t template_keyword_bit(uint32_t index)
    {
        return uint64_t{1} << (first_template_keyword_bit + index);
    }

    /**
     * @brief The binding of texture slot @p index in the per-material group:
     *        the engine's material-map bindings, in order, so a slot's
     *        number never collides with another group's (its sampler sits
     *        at the binding plus @c gpu::shader_bindings::sampler_offset).
     */
    ALPHA_API uint32_t material_texture_binding(uint32_t index);

    /** @brief Whether @p name can name a parameter, slot or keyword: an identifier, not reserved. */
    ALPHA_API bool valid_material_identifier(std::string_view name);

    /**
     * @brief Why a template's declarations cannot be used, or nothing when
     *        they can: an invalid or duplicate name, too many slots or
     *        keywords, a keyword that clashes with an engine one, or a
     *        slot's keyword that names no keyword.
     */
    ALPHA_API std::optional<std::string>
    validate_material_declarations(const std::vector<material_parameter>& parameters,
                                   const std::vector<material_texture_slot>& textures,
                                   const std::vector<std::string>& keywords);

    /**
     * @brief The @c uint4 words of an instance record that hold the
     *        texture and sampler indices of @p texture_count slots, two per
     *        slot; at least one, so the record is a multiple of 16 bytes.
     */
    ALPHA_API uint32_t material_record_texture_words(std::size_t texture_count);

    /**
     * @brief The size of an instance's record for a template drawing by
     *        index: the parameter block (@ref material_parameter_layout::size),
     *        then @ref material_record_texture_words words of indices.
     */
    ALPHA_API uint32_t material_record_size(const material_parameter_layout& layout, std::size_t texture_count);

    /**
     * @brief The defines a template with these declarations compiles both
     *        stages with: @c AE_MATERIAL_SET (@p material_set),
     *        @c AE_MATERIAL_PARAMS (the block's members, when there are
     *        parameters) and @c AE_MATERIAL_TEXTURES (the slots'
     *        declarations, when there are textures), which
     *        @c include/per_material.hlsli expands; and, for a record read
     *        by index, @c AE_MATERIAL_TEXTURE_WORDS and each slot's index as
     *        @c AE_MATERIAL_TEXTURE_<name>.
     */
    ALPHA_API gpu::shader_defines material_declaration_defines(const material_parameter_layout& layout,
                                                               const std::vector<material_texture_slot>& textures,
                                                               uint32_t material_set);

    /**
     * @brief The parameter block an instance holding @p values under the
     *        layout @p from takes under the layout @p to, when its template's
     *        declarations change (@c material_template::redeclare): each
     *        parameter of @p to that @p from declares with the same type keeps
     *        the instance's value, unless that value is @p from's default, in
     *        which case it takes @p to's, so an instance that kept a default
     *        follows it; every other parameter takes its default.
     */
    ALPHA_API std::vector<std::byte> carry_material_parameters(const material_parameter_layout& from,
                                                               std::span<const std::byte> values,
                                                               const material_parameter_layout& to);

    /**
     * @brief For each texture slot of @p to, the index of the slot of @p from
     *        whose binding it keeps when its template's declarations change:
     *        the slot of the same name and dimension, else @p from's size (the
     *        slot starts empty).
     */
    ALPHA_API std::vector<std::size_t> carry_material_textures(const std::vector<material_texture_slot>& from,
                                                               const std::vector<material_texture_slot>& to);

    /**
     * @brief The keyword set an instance with @p keywords under a template
     *        whose own keywords are @p from takes under one whose own keywords
     *        are @p to: the engine keywords it set (the low bits) but
     *        @p texture_keywords, the bits its texture slots set, which it sets
     *        again for the slots it keeps bound; and each of its own keywords
     *        that @p to declares, at its new bit.
     */
    ALPHA_API uint64_t carry_template_keywords(uint64_t keywords,
                                               const std::vector<std::string>& from,
                                               uint64_t texture_keywords,
                                               const std::vector<std::string>& to);
} // namespace rendering_engine
