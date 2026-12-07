// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file spirv_reflection.hpp
 * @brief What a SPIR-V module binds and the locations of its stage inputs,
 *        read from the module itself, and the check of a pipeline's
 *        declared bind-group layouts against what it binds.
 *
 * A pipeline names its bind-group layouts by hand, beside the shaders it
 * is built from; nothing but this check ties the two together. A backend
 * reflects every module it is handed (@ref reflect_spirv) and checks each
 * pipeline's layouts against its stages (@ref check_pipeline_bindings)
 * before it builds it, so a shader that reads a resource its pipeline
 * does not declare, or declares as another kind, or in a group it does
 * not mark the stage for, fails at once with both sides named, rather
 * than as a validation-layer message or undefined behaviour at draw time.
 * The locations a vertex stage takes its inputs at are the vertex
 * attributes its pipeline declares (vertex_input.hpp).
 *
 * Device-free: it reads SPIR-V words and the RHI's layout descriptors.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /** @brief The kind of resource a module declares at a binding, as SPIR-V types it. */
    enum class reflected_kind
    {
        uniform_buffer,
        storage_buffer,
        /** @brief A sampled image: a texture. */
        texture,
        /** @brief A storage image. */
        storage_texture,
        sampler,
        /** @brief A combined image and sampler, which the binding model has no slot for. */
        combined_texture_sampler,
        /** @brief An acceleration structure a ray query traces through. */
        acceleration_structure,
    };

    /** @brief One resource a module declares. */
    struct reflected_binding
    {
        /** @brief The bind group (SPIR-V DescriptorSet). */
        uint32_t group{0};
        uint32_t binding{0};
        reflected_kind kind{reflected_kind::uniform_buffer};
        /** @brief The variable's name in the module, when it carries one; for diagnostics. */
        std::string name;
    };

    /**
     * @brief What a module binds, the bytes of push constants it reads and
     *        the locations of its stage inputs.
     */
    struct shader_reflection
    {
        std::vector<reflected_binding> bindings;
        /** @brief The end of the push-constant block's last member; 0 when it has none. */
        uint32_t push_constant_bytes{0};
        /**
         * @brief Every location an entry point of the module takes a stage
         *        input at, ascending: for a vertex stage, the vertex
         *        attributes it reads. An input that spans several locations
         *        (a matrix, an array) lists each of them; a built-in has none.
         */
        std::vector<uint32_t> input_locations;
    };

    /**
     * @brief Reflects the resources a SPIR-V module declares and the stage
     *        inputs its entry points take.
     *
     * Every variable decorated with a descriptor set and binding is listed,
     * whether or not the entry point reaches it (a compiler drops the ones
     * it does not; a module that keeps one asks for its slot anyway). An
     * input is listed when an entry point's interface names it, as the
     * stage's input interface is what reads its attributes.
     * @return The reflection, or nothing when @p spirv is not a well-formed
     *         SPIR-V module.
     */
    std::optional<shader_reflection> reflect_spirv(std::span<const uint32_t> spirv);

    /** @brief The bit of @ref shader_stages that names @p stage. */
    shader_stages shader_stage_bit(shader_stage stage);

    /** @brief One stage of a pipeline, as @ref check_pipeline_bindings reads it. */
    struct reflected_stage
    {
        shader_stage stage{shader_stage::vertex};
        const shader_reflection* reflection{nullptr};
    };

    /**
     * @brief Checks a pipeline's bind-group layouts against what its stages
     *        bind.
     *
     * Every resource a stage declares must sit in a group the pipeline has
     * a layout for, at a binding that layout declares, of the same kind and
     * marked for that stage, a sampler at a texture slot's sampler binding
     * only where that slot has its own sampler; and every stage's push
     * constants must fit in @p push_constant_bytes.
     *
     * @param groups The layout of each group, by group index; a null entry
     *        is a group the pipeline leaves empty.
     * @return Every mismatch, one per line, naming the stage, the group,
     *         the binding and the variable; empty when they agree.
     */
    std::string check_pipeline_bindings(std::span<const reflected_stage> stages,
                                        std::span<const bind_group_layout_descriptor* const> groups,
                                        uint32_t push_constant_bytes);
} // namespace rendering_engine::gpu
