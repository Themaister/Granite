#version 450
precision highp float;
precision highp int;

#extension GL_EXT_samplerless_texture_functions : require
#include "../inc/subgroup_extensions.h"

#define LIGHTING_NO_AMBIENT
#include "lighting.h"

layout(input_attachment_index = 0, set = 3, binding = 0) uniform mediump subpassInput BaseColor;
layout(input_attachment_index = 1, set = 3, binding = 1) uniform mediump subpassInput Normal;
layout(input_attachment_index = 2, set = 3, binding = 2) uniform mediump subpassInput PBR;
layout(input_attachment_index = 3, set = 3, binding = 3) uniform subpassInput Depth;

// Denoised, without modulation from base color texture. Apply those now.
layout(set = 3, binding = 4) uniform texture2D uDiffuse;
layout(set = 3, binding = 5) uniform texture2D uSpecular;

layout(location = 0) out mediump vec3 FragColor;
layout(location = 0) in vec4 vClip;

void main()
{
    // Load material information.
    mediump vec2 mr = subpassLoad(PBR).xy;
    mediump vec4 base_color_ambient = subpassLoad(BaseColor);

    // Modulate denoised light by albedo.
    FragColor = compute_lighting_prefiltered(
            base_color_ambient.rgb, mr.x,
            texelFetch(uDiffuse, ivec2(gl_FragCoord.xy), 0).rgb,
            texelFetch(uSpecular, ivec2(gl_FragCoord.xy), 0).rgb);

    FragColor = texelFetch(uDiffuse, ivec2(gl_FragCoord.xy), 0).aaa;
}