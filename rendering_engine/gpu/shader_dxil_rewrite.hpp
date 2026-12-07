// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_dxil_rewrite.hpp
 * @brief The rewrite that turns the engine's Vulkan-annotated HLSL into
 *        HLSL a DXIL compile gives Direct3D 12 the same interface from.
 *
 * The shaders carry their interface as Vulkan attributes, which a DXIL
 * compile ignores. Run over a source after the preprocessor (so every
 * binding is a number, or a sum of numbers), the rewrite turns them into
 * what Direct3D 12 reads:
 *   - @c [[vk::binding(b, g)]] on a resource becomes @c register(Xb, spaceg),
 *     with @c X the resource's register class (@c b for a constant buffer,
 *     @c u for a writable resource, @c s for a sampler, @c t otherwise), so
 *     the root signature names every resource at its binding number in the
 *     register space of its group;
 *   - an unbounded array (the bindless tables, which all share one Vulkan
 *     binding) goes to a register space of its own type instead, from
 *     @ref dxil_bindless_space (@ref dxil_bindless_space_of), since DXIL
 *     takes one unbounded range per space;
 *   - @c [[vk::push_constant]] becomes @c register(b0, space8), where the
 *     root signature keeps its root constants (@ref dxil_push_constant_space);
 *   - @c [[vk::location(n)]] on a stage input or output makes its semantic
 *     @c LOC<n> (system values keep theirs), so a vertex attribute is found
 *     by location and a varying matches across stages by location, as
 *     on Vulkan;
 *   - in a vertex stage, @c SV_InstanceID becomes the attribute
 *     @c AE_INSTANCE_INDEX, which the device feeds from a buffer of
 *     instance indices: Direct3D 12's instance ID starts at 0 whatever the
 *     draw's first instance, where Vulkan's (the engine's convention)
 *     counts from it;
 *   - a fragment parameter decorated as the point-sprite coordinate
 *     (@c [[vk::ext_decorate(11, 16)]], BuiltIn PointCoord) is dropped and
 *     its name defined as the centre, (0.5, 0.5): Direct3D 12 draws a
 *     point as one pixel;
 *   - every other Vulkan attribute is dropped.
 * It is device-free and unit-tested.
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /** @brief The register space the push-constant block is put in. */
    constexpr uint32_t dxil_push_constant_space = 8;

    /** @brief The first register space of the unbounded (bindless) arrays. */
    constexpr uint32_t dxil_bindless_space = 16;

    /**
     * @brief The register space an unbounded array of @p type (its resource
     *        type without template arguments: @c Texture2D,
     *        @c Texture2DArray, @c TextureCube, @c Texture3D, @c SamplerState)
     *        is put in, or -1 for a type that has none.
     */
    int32_t dxil_bindless_space_of(std::string_view type);

    /** @brief The semantic a vertex stage's instance index is read through. */
    constexpr std::string_view dxil_instance_index_semantic = "AE_INSTANCE_INDEX";

    /**
     * @brief Whether @p source, HLSL after the preprocessor, traces rays
     *        inline (names @c RayQuery or @c RaytracingAccelerationStructure
     *        as an identifier), which a DXIL compile needs shader model 6.5
     *        for; every other shader compiles for 6.0.
     */
    bool dxil_needs_ray_query(std::string_view source);

    /**
     * @brief The macro every DXIL compile defines: Direct3D 12's vertex
     *        index of an indexed draw leaves out the base vertex
     *        (@c device_features::vertex_index_includes_base_vertex is
     *        false), so a stage that hands on a vertex index of its own, as
     *        a mesh stage does, leaves it out too where this is defined.
     */
    constexpr std::string_view dxil_vertex_index_define = "AE_VERTEX_INDEX_EXCLUDES_BASE_VERTEX";

    /** @brief What @ref rewrite_for_dxil did besides the rewrite itself. */
    struct dxil_rewrite_result
    {
        std::string source;
        /** @brief An attribute whose binding expression could not be read, with the reason; empty when none. */
        std::string error;
    };

    /**
     * @brief Rewrites @p preprocessed, HLSL after the preprocessor, for a
     *        DXIL compile of its @p stage (see the file comment).
     */
    dxil_rewrite_result rewrite_for_dxil(std::string_view preprocessed, shader_stage stage);
} // namespace rendering_engine::gpu
