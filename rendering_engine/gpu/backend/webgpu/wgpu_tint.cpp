// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <rendering_engine/gpu/wgsl.hpp>

#include "src/tint/api/tint.h"

namespace rendering_engine::gpu
{
    std::optional<std::string> wgsl_from_spirv(std::span<const uint32_t> spirv, std::string& error)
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
        tint::Result<std::string> result = tint::SpirvToWgsl(spirv_for_wgsl_translation(spirv), options);
        if (result != tint::Success)
        {
            error = result.Failure().reason;
            return std::nullopt;
        }
        std::string wgsl;
        if (!bind_push_constants(result.Get(), wgsl_push_constant_group, wgsl_push_constant_binding, wgsl, error))
        {
            error = "its push constants cannot be bound: " + error;
            return std::nullopt;
        }
        return wgsl;
    }
} // namespace rendering_engine::gpu
