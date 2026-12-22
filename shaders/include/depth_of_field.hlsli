// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What every stage of the depth of field (depth_of_field_pass) shares: its
// params block, the std140 mirror of pack_depth_of_field_params
// (rendering_engine/passes/post/depth_of_field.hpp), bound at binding 3 of
// group 0 beside the stage's textures at 0 to 2, and the circle of
// confusion of a scene depth.
//
// A circle of confusion is the signed radius, in half-resolution pixels, of
// the blur of a point: negative in front of the focus (the near field),
// positive behind it (the far field). The half-resolution stages keep it in
// the alpha channel beside the colour.
#ifndef AE_DEPTH_OF_FIELD_HLSLI
#define AE_DEPTH_OF_FIELD_HLSLI

// The most taps a kernel has (depth_of_field_max_taps).
#define DOF_MAX_TAPS 81

// Half-resolution texels along each side of a tile of the near field's
// reach (depth_of_field_tile_size).
#define DOF_TILE_SIZE 4

struct DepthOfField
{
    // x: the blur's radius at infinity, y: the distance in focus (world
    // units), z: the largest radius, w: the kernel's tap count.
    float4 coc;
    // x, y: the perspective's depth terms (the view depth of the window
    // depth d is y / (d + x)), z: tiles the near field's reach is dilated
    // by each way.
    float4 depth;
    // Per tap: x, y where it samples, in units of the blur's radius (image
    // space, y down); z its distance in the aperture's own measure, the
    // fraction of the radius the aperture spans in its direction.
    float4 taps[DOF_MAX_TAPS];
};

[[vk::binding(3, 0)]] ConstantBuffer<DepthOfField> u_dof;

// The view depth (a positive distance along the camera's forward axis) of
// the window depth d; mirrors depth_of_field_view_depth.
float dof_view_depth(float d)
{
    return u_dof.depth.y / max(d + u_dof.depth.x, 1.0e-12);
}

// The signed circle of confusion of the window depth d, held to the
// largest radius.
float dof_radius(float d)
{
    float view = max(dof_view_depth(d), 1.0e-4);
    float radius = u_dof.coc.x * (1.0 - u_dof.coc.y / view);
    return clamp(radius, -u_dof.coc.z, u_dof.coc.z);
}

// The kernel's tap count, at least the centre.
uint dof_tap_count()
{
    return clamp((uint)u_dof.coc.w, 1u, (uint)DOF_MAX_TAPS);
}

// The texel a tap at offset (in texels) from the centre of the texel
// pixel lands in, held to the image.
int2 dof_tap_texel(int2 pixel, float2 offset, int2 size)
{
    return clamp((int2)floor((float2)pixel + 0.5 + offset), int2(0, 0), size - 1);
}

#endif // AE_DEPTH_OF_FIELD_HLSLI
