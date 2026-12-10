// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <mutex>
#include <string>
#include <vector>

#include <rendering_engine/gpu/backend/webgpu/wgpu_device.hpp>

#include "src/tint/api/tint.h"

namespace rendering_engine::gpu::backend::webgpu
{
    bool spirv_to_wgsl(const std::vector<uint32_t>& spirv, std::string& out, std::string& error)
    {
        static std::once_flag initialized;
        std::call_once(initialized, [] { tint::Initialize(); });
        tint::wgsl::writer::Options options{};
        // HLSL samples with implicit derivatives in control flow WGSL's
        // uniformity analysis cannot prove uniform; the engine's shaders were
        // written for the backends that allow it.
        options.allow_non_uniform_derivatives = true;
        // Every extension and language feature may appear in the output:
        // the push constants come out as var<immediate>, which the device
        // turns into a uniform buffer (rendering_engine/gpu/wgsl.hpp).
        options.allowed_features = tint::wgsl::AllowedFeatures::Everything();
        tint::Result<std::string> result = tint::SpirvToWgsl(spirv, options);
        if (result != tint::Success)
        {
            error = result.Failure().reason;
            return false;
        }
        out = std::move(result.Get());
        return true;
    }
} // namespace rendering_engine::gpu::backend::webgpu
