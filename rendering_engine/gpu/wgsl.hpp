// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wgsl.hpp
 * @brief What the WebGPU backend reads from, and changes in, a WGSL shader module: the module-scope resource
 *        declarations, which decide its bind group layouts, and the push constants, which WebGPU lacks.
 *
 * The WebGPU backend (backend/webgpu/) takes every shader as WGSL: Tint's translation of the SPIR-V the engine
 * compiles (at run time in a tools build on desktop Dawn, at build time into the table by alpha_shaderc). A
 * translated module declares its push constants as one @c var<immediate>, which browser WebGPU does not have;
 * @ref bind_push_constants turns it into a uniform buffer at a reserved binding
 * (@ref wgsl_push_constant_group, @ref wgsl_push_constant_binding), which the backend fills from its ring of
 * per-draw data and binds with a dynamic offset, as Direct3D 12 maps push constants to root constants.
 *
 * WebGPU checks a bind group layout's entries against each shader's declarations more closely than the engine's
 * layouts describe them: a depth texture or an integer one, a comparison sampler, a read-only storage buffer.
 * @ref reflect_wgsl reads those from the module's declarations, so the backend derives each layout from the
 * pipeline's shaders.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /** @brief The bind group the WebGPU backend binds push constants in: the last of the four. */
    constexpr uint32_t wgsl_push_constant_group = 3;

    /**
     * @brief The binding the WebGPU backend binds push constants at, past every binding the engine's layouts use
     *        (textures below @c sampler_binding_offset, their samplers below twice that).
     */
    constexpr uint32_t wgsl_push_constant_binding = 200;

    /** @brief What a module-scope resource declaration of a WGSL module binds. */
    enum class wgsl_resource_kind
    {
        uniform_buffer,         /**< @c var<uniform>. */
        storage_buffer,         /**< @c var<storage, read_write>. */
        read_only_storage,      /**< @c var<storage> or @c var<storage, read>. */
        sampler,                /**< @c sampler. */
        comparison_sampler,     /**< @c sampler_comparison. */
        texture,                /**< A sampled texture: @c texture_2d<f32>, @c texture_depth_2d, ... */
        storage_texture,        /**< @c texture_storage_2d<format, access>, ... */
        acceleration_structure, /**< @c acceleration_structure. */
    };

    /** @brief The texel type a sampled texture declares. */
    enum class wgsl_sample_type
    {
        float_type, /**< @c f32. */
        sint_type,  /**< @c i32. */
        uint_type,  /**< @c u32. */
        depth,      /**< A @c texture_depth_* type. */
    };

    /** @brief One module-scope resource declaration of a WGSL module. */
    struct wgsl_binding
    {
        uint32_t group{0};
        uint32_t binding{0};
        wgsl_resource_kind kind{wgsl_resource_kind::uniform_buffer};
        /** @brief A texture's texel type. */
        wgsl_sample_type sample_type{wgsl_sample_type::float_type};
        /** @brief A texture's or storage texture's dimension (@c texture_dimension::d2 for 1D and multisampled 2D). */
        texture_dimension dimension{texture_dimension::d2};
        /** @brief Whether a texture is multisampled. */
        bool multisampled{false};
        /** @brief A storage texture's texel format, as WGSL names it (@c rgba8unorm, @c r32float, ...). */
        std::string storage_format;
        /** @brief A storage texture's access. */
        storage_access access{storage_access::read_write};
    };

    /**
     * @brief @p spirv as Tint's SPIR-V reader takes it, for a module the engine compiled for Vulkan.
     *
     * Tint validates for Vulkan 1.1 (SPIR-V 1.3) and the engine compiles SPIR-V 1.5: the version is lowered to
     * 1.3, and each entry point's interface keeps only its input and output variables, which SPIR-V 1.3 lists
     * alone; nothing else the engine's shaders use changed between the two. WebGPU has neither a point size nor a
     * point coordinate: a variable with either built-in becomes a private one, so a stage that writes the size or
     * reads the coordinate still translates, and a point draws one pixel, as on Direct3D 12. A module that does
     * not parse is returned unchanged.
     */
    std::vector<uint32_t> spirv_for_wgsl_translation(std::span<const uint32_t> spirv);

    /** @brief What @c alpha_shaderc does with a variant that needs what WebGPU's tier lacks. */
    enum class wgsl_tier_response
    {
        leave_out, /**< The WebGPU device never asks for such a variant: the table holds no WGSL for it. */
        refuse,    /**< No shader may need it: the build fails, naming the variant and the feature. */
    };

    /** @brief What a SPIR-V module needs that WebGPU's tier lacks, and what to do about it. */
    struct wgsl_tier_gap
    {
        /** @brief The feature as a message names it ("ray queries", "64-bit atomics"). */
        std::string feature;
        wgsl_tier_response response{wgsl_tier_response::leave_out};
    };

    /**
     * @brief What the SPIR-V module @p spirv needs that WebGPU's tier lacks, or nothing when it needs none of it.
     *
     * The features the WebGPU device grants none of (device_features: mesh shaders, ray queries, bindless
     * descriptor arrays, image atomics, geometry shaders, tessellation), and a storage texture of a format outside
     * @ref webgpu_storage_usage (webgpu_limits.hpp), are left out, as the renderer never asks the
     * device for such a variant. What no shader may need is refused: 64-bit atomics. The first such use in the module
     * is the one named.
     */
    std::optional<wgsl_tier_gap> find_wgsl_tier_gap(std::span<const uint32_t> spirv);

    /**
     * @brief The feature @ref find_wgsl_tier_gap names for @p spirv, whatever the response to it, or empty when the
     *        module needs none that the tier lacks.
     */
    std::string wgsl_unsupported_feature(std::span<const uint32_t> spirv);

    /**
     * @brief The module-scope resource declarations of @p wgsl (`@group(g) @binding(b) var ...`), in the order
     *        they appear; empty when it declares none. A declaration this does not recognise is left out.
     */
    std::vector<wgsl_binding> reflect_wgsl(std::string_view wgsl);

    /**
     * @brief Writes to @p out @p wgsl with its push constants (a @c var<immediate> declaration) declared as a
     *        uniform buffer at @p group and @p binding, and without the @c enable directive of the immediate
     *        address space. A module with no push constants is copied as it is.
     * @return Whether it succeeded: false, with @p error set, for a module that declares more than one
     *         @c var<immediate>, or already declares a resource at @p group and @p binding.
     */
    bool
    bind_push_constants(std::string_view wgsl, uint32_t group, uint32_t binding, std::string& out, std::string& error);

    /**
     * @brief The WGSL the WebGPU backend runs for the SPIR-V module @p spirv: the module made translatable
     *        (@ref spirv_for_wgsl_translation), translated by Tint, with its push constants bound at
     *        @ref wgsl_push_constant_group and @ref wgsl_push_constant_binding (@ref bind_push_constants).
     * @return The WGSL; empty, with @p error set, when Tint rejects the module, its push constants cannot be
     *         bound, or the build has no Tint: no WebGPU backend, or the web build's, on the browser's WebGPU.
     */
    std::optional<std::string> wgsl_from_spirv(std::span<const uint32_t> spirv, std::string& error);

    /**
     * @brief @p wgsl in whole words, as the shader table and a shader module's code hold it (@c shader_target::wgsl):
     *        its bytes in order, then NULs to the end of the last word, at least one.
     */
    std::vector<uint32_t> wgsl_words(std::string_view wgsl);

    /**
     * @brief The WGSL text of @p words (@ref wgsl_words): its bytes up to the first NUL. Empty for code that begins
     *        with the SPIR-V magic number.
     */
    std::string_view wgsl_text(std::span<const uint32_t> words);
} // namespace rendering_engine::gpu
