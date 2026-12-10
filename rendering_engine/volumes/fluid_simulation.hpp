// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file fluid_simulation.hpp
 * @brief A grid fluid: smoke and fire in a box of cells, stepped on the GPU
 *        (@c shaders/passes/fluid_simulation.hlsl) and on the CPU by
 *        @ref step_fluid, its twin.
 *
 * **The grid.** A box of @ref fluid_settings::resolution cells of
 * @ref fluid_settings::cell_size world units, centred on its node across
 * X and Y and standing on it along +Z, the way smoke rises. Velocity is
 * kept on the cells' faces (a MAC grid): a cell's @c u is the X velocity
 * on its -X face, @c v the Y velocity on its -Y face and @c w the Z
 * velocity on its -Z face, so the divergence the pressure solve removes is
 * measured by the same differences the projection applies. Density and
 * temperature, kept as its excess over @ref fluid_settings::ambient_temperature,
 * sit at the cells' centres. The box's walls are closed: the faces on them,
 * and the faces of the cells an obstacle covers, carry no velocity.
 *
 * **A step** of @c dt seconds (Stam's stable fluids, after Fedkiw et al.'s
 * smoke and the GPU Gems 3 3D fluid):
 *  1. the sources add density and heat to the cells they cover at their
 *     rates and pull the faces there toward their velocity, and buoyancy
 *     lifts each cell's +Z faces by its heat and weighs them down by its
 *     density;
 *  2. vorticity confinement pushes the faces around the swirls the grid
 *     smooths away, by @ref fluid_settings::vorticity;
 *  3. the velocity advects itself semi-Lagrangian: each face takes the
 *     velocity found by tracing the velocity back from it over @c dt,
 *     trilinear between faces, and loses @ref fluid_settings::velocity_dissipation;
 *  4. its divergence is measured per cell, and
 *     @ref fluid_settings::pressure_iterations weighted Jacobi iterations
 *     (@ref k_fluid_jacobi_weight), from the last step's pressure, solve
 *     for the pressure that removes it; the
 *     projection subtracts the pressure's gradient from the faces;
 *  5. density and temperature advect through the projected velocity, the
 *     density losing @ref fluid_settings::density_dissipation a second and
 *     the heat cooling toward the ambient by @ref fluid_settings::cooling.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The shape of a fluid source or obstacle. */
    enum class fluid_shape : std::uint8_t
    {
        /** @brief Covers nothing. */
        none,
        /** @brief A ball of radius @c size.x around the centre. */
        sphere,
        /** @brief A box of extents @c size around the centre. */
        box,
    };

    /** @brief What a source adds where it covers the grid, in the box's frame. */
    struct fluid_source
    {
        fluid_shape shape{fluid_shape::none};
        /** @brief The centre in the node's space, metres from the node. */
        core::math::vec3 center{0.0f};
        /** @brief A sphere's radius in x, or a box's full extents. */
        core::math::vec3 size{0.5f};
        /** @brief Density added per second. */
        float density_rate{0.0f};
        /** @brief Kelvin added per second. */
        float temperature_rate{0.0f};
        /** @brief The velocity the faces it covers are pulled toward, metres a second. */
        core::math::vec3 velocity{0.0f};
    };

    /** @brief A shape the fluid flows around, in the box's frame. */
    struct fluid_obstacle
    {
        fluid_shape shape{fluid_shape::none};
        core::math::vec3 center{0.0f};
        core::math::vec3 size{0.5f};
    };

    /** @brief The most sources and obstacles a fluid takes. */
    inline constexpr std::size_t max_fluid_sources = 4;
    inline constexpr std::size_t max_fluid_obstacles = 4;

    /** @brief The weight of each Jacobi iteration of the pressure solve (@c FLUID_JACOBI_WEIGHT in the shader). */
    inline constexpr float k_fluid_jacobi_weight = 2.0f / 3.0f;

    /** @brief The most cells a fluid's grid has along an axis. */
    inline constexpr std::uint32_t max_fluid_resolution = 128;

    /** @brief A grid fluid's simulation. */
    struct fluid_settings
    {
        /** @brief Cells along X, Y and Z, each held to [4, @ref max_fluid_resolution]. */
        std::array<std::uint32_t, 3> resolution{32, 32, 64};
        /** @brief A cell's side, in world units of the node's space. */
        float cell_size{0.125f};
        /** @brief Upward acceleration per kelvin of heat, metres a second squared. */
        float buoyancy{0.02f};
        /** @brief Downward acceleration per unit of density. */
        float weight{0.5f};
        /** @brief The temperature heat is measured from, kelvin. */
        float ambient_temperature{300.0f};
        /** @brief The share of its heat a cell loses each second, as an exponential rate. */
        float cooling{0.8f};
        /** @brief The share of its density a cell loses each second. */
        float density_dissipation{0.2f};
        /** @brief The share of its velocity a face loses each second. */
        float velocity_dissipation{0.0f};
        /** @brief Vorticity confinement's strength. */
        float vorticity{3.0f};
        /** @brief Jacobi iterations of the pressure solve, an even number in [2, 200]. */
        std::uint32_t pressure_iterations{30};
        /** @brief The seconds a step simulates. */
        float time_step{1.0f / 60.0f};
        std::array<fluid_source, max_fluid_sources> sources{};
        std::array<fluid_obstacle, max_fluid_obstacles> obstacles{};
    };

    /** @brief @p settings' resolution held to what the grid takes. */
    ALPHA_API std::array<std::uint32_t, 3> fluid_resolution(const fluid_settings& settings) noexcept;

    /** @brief @p settings' pressure iterations held even and within [2, 200]. */
    ALPHA_API std::uint32_t fluid_pressure_iterations(const fluid_settings& settings) noexcept;

    /** @brief The near corner of the grid's box in the node's space: centred across X and Y, standing on the node. */
    ALPHA_API core::math::vec3 fluid_box_min(const fluid_settings& settings) noexcept;

    /** @brief The far corner of the grid's box. */
    ALPHA_API core::math::vec3 fluid_box_max(const fluid_settings& settings) noexcept;

    /** @brief Whether the point @p local of the node's space lies inside @p shape at @p center of @p size. */
    ALPHA_API bool fluid_shape_contains(fluid_shape shape,
                                        const core::math::vec3& center,
                                        const core::math::vec3& size,
                                        const core::math::vec3& local) noexcept;

    /** @brief A grid's state on the CPU, the twin of the GPU's textures. */
    struct ALPHA_API fluid_grid
    {
        /** @brief A grid of @p resolution cells, at rest and empty. */
        explicit fluid_grid(const std::array<std::uint32_t, 3>& resolution);

        std::array<std::uint32_t, 3> resolution{};
        /** @brief Each cell's -X face's X velocity. */
        std::vector<float> u;
        /** @brief Each cell's -Y face's Y velocity. */
        std::vector<float> v;
        /** @brief Each cell's -Z face's Z velocity. */
        std::vector<float> w;
        std::vector<float> density;
        /** @brief Each cell's heat, kelvin above the ambient. */
        std::vector<float> heat;
        std::vector<float> pressure;

        /** @brief The index of cell (@p x, @p y, @p z). */
        [[nodiscard]] std::size_t index(std::uint32_t x, std::uint32_t y, std::uint32_t z) const noexcept
        {
            return (static_cast<std::size_t>(z) * resolution[1] + y) * resolution[0] + x;
        }
    };

    /** @brief Steps @p grid by @p dt seconds of @p settings, the CPU twin of a GPU step. */
    ALPHA_API void step_fluid(fluid_grid& grid, const fluid_settings& settings, float dt);

    /** @brief Step 1: the sources and buoyancy. */
    ALPHA_API void apply_fluid_sources(fluid_grid& grid, const fluid_settings& settings, float dt);

    /** @brief Step 2: vorticity confinement. */
    ALPHA_API void apply_fluid_vorticity(fluid_grid& grid, const fluid_settings& settings, float dt);

    /** @brief Step 3: the velocity advected through itself. */
    ALPHA_API void advect_fluid_velocity(fluid_grid& grid, const fluid_settings& settings, float dt);

    /** @brief Step 4: the pressure solved, @p iterations Jacobi iterations, and projected out of the velocity. */
    ALPHA_API void project_fluid(fluid_grid& grid, const fluid_settings& settings, std::uint32_t iterations);

    /** @brief Step 5: density and heat advected, dissipated and cooled. */
    ALPHA_API void advect_fluid_scalars(fluid_grid& grid, const fluid_settings& settings, float dt);

    /** @brief Each cell's divergence, per second, measured on the faces as the projection does. */
    ALPHA_API std::vector<float> fluid_divergence(const fluid_grid& grid, const fluid_settings& settings);

    /** @brief Whether cell (@p x, @p y, @p z) is covered by an obstacle. */
    ALPHA_API bool
    fluid_cell_solid(const fluid_settings& settings, std::uint32_t x, std::uint32_t y, std::uint32_t z) noexcept;

    /** @brief The std140 parameter block the fluid kernels read, mirroring @c FluidParams in the shader. */
    struct gpu_fluid_params
    {
        /** @brief xyz the resolution, w the cell size. */
        float grid[4];
        /** @brief xyz the box's near corner in the node's space, w the step's seconds. */
        float origin[4];
        /** @brief x buoyancy, y weight, z cooling, w density dissipation. */
        float forces[4];
        /** @brief x velocity dissipation, y vorticity, z source count, w obstacle count. */
        float flow[4];
        /** @brief Per source: centre and shape, size and density rate, velocity and temperature rate. */
        float sources[max_fluid_sources][12];
        /** @brief Per obstacle: centre and shape, size. */
        float obstacles[max_fluid_obstacles][8];
    };
    static_assert(sizeof(gpu_fluid_params) == 64 + max_fluid_sources * 48 + max_fluid_obstacles * 32,
                  "gpu_fluid_params mirrors the shader's FluidParams");

    /** @brief Packs @p settings' step of @p dt seconds for the kernels. */
    ALPHA_API gpu_fluid_params pack_fluid_params(const fluid_settings& settings, float dt) noexcept;
} // namespace rendering_engine
