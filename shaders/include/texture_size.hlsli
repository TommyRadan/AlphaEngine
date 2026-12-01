// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The size of a texture's mip level, in texels, as a signed integer vector
// (a 2D array's layer count in z): the query a shader names once rather
// than spelling GetDimensions' out-parameters at every use.
#ifndef AE_TEXTURE_SIZE_HLSLI
#define AE_TEXTURE_SIZE_HLSLI

int2 texture_size(Texture2D<float4> source, uint level)
{
    uint width;
    uint height;
    uint levels;
    source.GetDimensions(level, width, height, levels);
    return int2(width, height);
}

int2 texture_size(Texture2D<uint4> source, uint level)
{
    uint width;
    uint height;
    uint levels;
    source.GetDimensions(level, width, height, levels);
    return int2(width, height);
}

int3 texture_size(Texture2DArray<float4> source, uint level)
{
    uint width;
    uint height;
    uint layers;
    uint levels;
    source.GetDimensions(level, width, height, layers, levels);
    return int3(width, height, layers);
}

int2 texture_size(TextureCube<float4> source, uint level)
{
    uint width;
    uint height;
    uint levels;
    source.GetDimensions(level, width, height, levels);
    return int2(width, height);
}

#endif // AE_TEXTURE_SIZE_HLSLI
