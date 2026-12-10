// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>

#include <rendering_engine/gpu/backend/d3d12/d3d12_mesh_dispatch.hpp>

namespace
{
    namespace d3d12 = rendering_engine::gpu::backend::d3d12;
} // namespace

TEST_CASE("d3d12 mesh dispatch: mesh shaders need shader model 6.5 and the first mesh shader tier")
{
    CHECK(d3d12::mesh_shaders_supported(0x65, 10, false));
    CHECK(d3d12::mesh_shaders_supported(0x67, 10, false));
    // Shader model 6.4, or no mesh shader tier.
    CHECK_FALSE(d3d12::mesh_shaders_supported(0x64, 10, false));
    CHECK_FALSE(d3d12::mesh_shaders_supported(0x66, 0, false));
}

TEST_CASE("d3d12 mesh dispatch: the software adapter draws without mesh shaders whatever it reports")
{
    CHECK_FALSE(d3d12::mesh_shaders_supported(0x65, 10, true));
    CHECK_FALSE(d3d12::mesh_shaders_supported(0x69, 10, true));
}

TEST_CASE("d3d12 mesh dispatch: a launch keeps to 65535 workgroups along an axis and 2^22 in all")
{
    CHECK(d3d12::mesh_dispatch_fits(1, 1, 1));
    CHECK(d3d12::mesh_dispatch_fits(65535, 1, 1));
    CHECK(d3d12::mesh_dispatch_fits(1, 1, 65535));
    CHECK(d3d12::mesh_dispatch_fits(2048, 2048, 1));
    CHECK_FALSE(d3d12::mesh_dispatch_fits(65536, 1, 1));
    CHECK_FALSE(d3d12::mesh_dispatch_fits(1, 65536, 1));
    CHECK_FALSE(d3d12::mesh_dispatch_fits(2048, 2049, 1));
    // The product is taken in 64 bits.
    CHECK_FALSE(d3d12::mesh_dispatch_fits(65535, 65535, 65535));
}

TEST_CASE("d3d12 mesh dispatch: an indirect launch's stride is at least its three workgroup counts")
{
    CHECK(d3d12::mesh_dispatch_stride(0) == 12);
    CHECK(d3d12::mesh_dispatch_stride(12) == 12);
    CHECK(d3d12::mesh_dispatch_stride(16) == 16);
    CHECK(d3d12::mesh_dispatch_stride(32) == 32);
}
