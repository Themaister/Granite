#version 450
precision highp float;
precision highp int;

#extension GL_EXT_samplerless_texture_functions : require
#include "../inc/subgroup_extensions.h"

layout(std430, push_constant) uniform Registers
{
    vec4 inverse_view_projection_col2;
    vec3 camera_pos;
    vec3 camera_front;
    vec3 environment_color; // Replace with cubemap.
} registers;

#define LIGHTING_NO_AMBIENT
#include "lighting.h"
#include "../inc/restir.h"

layout(input_attachment_index = 0, set = 3, binding = 0) uniform mediump subpassInput BaseColor;
layout(input_attachment_index = 1, set = 3, binding = 1) uniform mediump subpassInput Normal;
layout(input_attachment_index = 2, set = 3, binding = 2) uniform mediump subpassInput PBR;
layout(input_attachment_index = 3, set = 3, binding = 3) uniform subpassInput Depth;

layout(set = 3, binding = 4) uniform utexture2D uReservoir;

layout(location = 0) out mediump vec3 FragColor;
layout(location = 0) in vec4 vClip;

void main()
{
    // Load material information.
    float depth = subpassLoad(Depth).x;
    mediump vec2 mr = subpassLoad(PBR).xy;
    mediump vec4 base_color_ambient = subpassLoad(BaseColor);
    mediump vec3 N = normalize(subpassLoad(Normal).xyz * 2.0 - 1.0);

    // Reconstruct positions.
    vec4 clip = vClip + depth * registers.inverse_view_projection_col2;
    vec3 pos = clip.xyz / clip.w;

    ResolvedReservoir reservoir = decode_reservoir(texelFetch(uReservoir, ivec2(gl_FragCoord.xy), 0).xy);

    if (is_reservoir_valid(reservoir))
    {
        FragColor = compute_lighting(
                base_color_ambient.rgb, N, mr.x, mr.y, 1.0, 1.0,
                pos, registers.camera_pos, registers.camera_front,
                normalize(reservoir.dir), registers.environment_color * reservoir.W_y);
    }
    else
    {
        FragColor = vec3(0.0);
    }
}