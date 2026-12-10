// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The stages of a generated light function shader (include/light_function.hlsli):
// a fullscreen triangle over a layer of the light-function atlas, from the
// vertex index alone, and a fragment stage that evaluates the graph at the
// texel's place in the light's space.
#ifndef AE_LIGHT_FUNCTION_STAGES_HLSLI
#define AE_LIGHT_FUNCTION_STAGES_HLSLI

struct light_function_varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 texCoord : TEXCOORD0;
};

light_function_varyings vs_main(uint vertexIndex : SV_VertexID)
{
    // The triangle (0, 0), (2, 0), (0, 2) in texture coordinates covers
    // the layer, whose top-left corner is texture coordinate (0, 0) and NDC
    // (-1, 1) (include/coordinates.hlsli).
    float2 uv = float2(float((vertexIndex << 1u) & 2u), float(vertexIndex & 2u));
    light_function_varyings output;
    output.position = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    output.texCoord = uv;
    return output;
}

float4 ps_main(light_function_varyings varyings) : SV_Target0
{
    light_function_input input;
    input.texCoord = varyings.texCoord;
    input.direction = light_function_direction(int(u_light_function.light.x), varyings.texCoord, u_light_function.light.y);
    light_function_output surface;
    surface.light = ((float3)(1.0));
    evaluate_light_function(input, surface);
    return float4(max(surface.light, ((float3)(0.0))), 1.0);
}

#endif // AE_LIGHT_FUNCTION_STAGES_HLSLI
