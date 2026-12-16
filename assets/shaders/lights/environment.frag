#version 450
precision highp float;
precision highp int;

#extension GL_EXT_samplerless_texture_functions : require
#include "../inc/subgroup_extensions.h"

#define LIGHTING_NO_AMBIENT
#define LIGHTING_H_MINIMAL
#include "lighting.h"

layout(input_attachment_index = 0, set = 3, binding = 0) uniform mediump subpassInput BaseColor;
layout(input_attachment_index = 1, set = 3, binding = 1) uniform mediump subpassInput Normal;
layout(input_attachment_index = 2, set = 3, binding = 2) uniform mediump subpassInput PBR;
layout(input_attachment_index = 3, set = 3, binding = 3) uniform subpassInput Depth;

// Denoised, without modulation from base color texture. Apply those now.
layout(set = 3, binding = 4) uniform texture2D uDiffuse;
layout(set = 3, binding = 5) uniform texture2D uSpecular;

#if defined(INDIRECT_CONTRIBUTION) && INDIRECT_CONTRIBUTION
layout(set = 3, binding = 6) uniform texture2D uDiffuseIndirect;
layout(set = 3, binding = 7) uniform texture2D uSpecularIndirect;
#endif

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

    FragColor = vec3(0);

#if defined(INDIRECT_CONTRIBUTION) && INDIRECT_CONTRIBUTION
    vec3 indirect_diffuse =
        texelFetch(uDiffuseIndirect, ivec2(gl_FragCoord.xy), 0).rgb;
    vec3 indirect_specular =
        texelFetch(uSpecularIndirect, ivec2(gl_FragCoord.xy), 0).rgb;

    FragColor += compute_lighting_prefiltered(
            base_color_ambient.rgb, mr.x, indirect_diffuse, indirect_specular);
#endif
}