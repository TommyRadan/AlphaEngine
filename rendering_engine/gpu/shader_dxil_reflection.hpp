// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_dxil_reflection.hpp
 * @brief What the Direct3D 12 backend reads from a DXIL module's
 *        reflection, and the record a precompiled module carries it in.
 *
 * The backend builds its root signatures from the registers a module
 * declares (a storage buffer as read or written picks the root view it is
 * bound through) and feeds a vertex stage's instance index when the stage
 * reads it. A module compiled at run time is reflected through DXC (a
 * tools build, which loads DXC anyway); a precompiled one carries the same
 * reflection, which @c alpha_shaderc took from DXC at build time, so a
 * build without runtime shader compilation never loads DXC.
 *
 * The record follows the DXIL container in the module's code, in whole
 * words: the tag @ref dxil_reflection_tag, the format
 * @ref dxil_reflection_version, the flags (bit 0: the stage reads the
 * instance index), the binding count, then four words per binding (the
 * register space, the register, the register class with the raw flag in
 * bit 8, and the structure stride). The container's own header gives its
 * size, so the code splits into the container the device compiles and the
 * record after it (@ref split_dxil_code).
 *
 * The vertex attributes a vertex stage takes are read from the container
 * itself (@ref dxil_input_locations), from its input signature, the part
 * DXC writes into every container, so they need neither DXC nor the
 * record. It is device-free and unit-tested.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rendering_engine::gpu
{
    /** @brief "AERF", the first word of a reflection record. */
    inline constexpr uint32_t dxil_reflection_tag = 0x46524541u;

    /** @brief The record's format, the word after its tag. */
    inline constexpr uint32_t dxil_reflection_version = 1;

    /** @brief What a shader declares at one register. */
    enum class dxil_register_class : uint8_t
    {
        cbv,
        srv,
        uav,
        sampler,
    };

    /** @brief One resource a module binds. */
    struct dxil_binding
    {
        uint32_t space{0};
        uint32_t reg{0};
        dxil_register_class kind{dxil_register_class::srv};
        /** @brief The element size of a structured buffer, 0 for anything else. */
        uint32_t structure_stride{0};
        /** @brief A byte-address buffer, viewed raw. */
        bool raw{false};

        bool operator==(const dxil_binding&) const = default;
    };

    /** @brief What the Direct3D 12 backend reads from a module's reflection. */
    struct dxil_reflection
    {
        /** @brief Every resource the module binds, in DXC's order. */
        std::vector<dxil_binding> bindings;
        /**
         * @brief The vertex stage reads the instance index (@c SV_InstanceID,
         *        which the DXIL compile turns into an instance-rate attribute).
         */
        bool instance_index{false};

        bool operator==(const dxil_reflection&) const = default;
    };

    /** @brief A module's code split into its DXIL container and the reflection record after it. */
    struct dxil_code
    {
        std::span<const uint32_t> container;
        /** @brief The record after the container; none when the code is the container alone. */
        std::optional<dxil_reflection> reflection;
    };

    /**
     * @brief Splits @p code into its container and its reflection record.
     * @return Nothing when @p code does not start with a DXIL container of
     *         whole words that fits in it, or when what follows the
     *         container is not one well-formed record of this format.
     */
    std::optional<dxil_code> split_dxil_code(std::span<const uint32_t> code);

    /** @brief Appends @p reflection to @p code, a DXIL container, as the record @ref split_dxil_code reads. */
    void append_dxil_reflection(std::vector<uint32_t>& code, const dxil_reflection& reflection);

    /**
     * @brief The locations of the attributes a DXIL container's input
     *        signature names, ascending.
     *
     * The DXIL compile gives every located stage input the semantic
     * @c LOC<location> (shader_dxil_rewrite.hpp), and the input signature
     * lists each one the stage declares, read or not, one entry per row (a
     * matrix or an array takes a location per row or element); Direct3D 12
     * requires an input layout element for every one of them. Inputs of
     * other semantics (system values, the instance index) are left out.
     *
     * @param container A DXIL container alone, without a record after it
     *        (@ref dxil_code::container).
     * @return Nothing when @p container is not a container of whole words
     *         holding a well-formed input signature part.
     */
    std::optional<std::vector<uint32_t>> dxil_input_locations(std::span<const uint32_t> container);
} // namespace rendering_engine::gpu
