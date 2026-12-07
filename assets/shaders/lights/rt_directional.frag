#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int8 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_ray_flags_primitive_culling : require

#include "../inc/meshlet_payload_constants.h"
#include "../inc/meshlet_render_types.h"

// This is only a test shader. The lighting model is obviously completely busted.

layout(set = 2, binding = 0) uniform accelerationStructureEXT GLOBAL_RTAS;
layout(set = 2, binding = 1) uniform sampler GLOBAL_SAMPLERS[2];
layout(set = 1, binding = 0) uniform texture2D GLOBAL_IMAGES[];

struct RuntimeHeaderDecoded
{
    uint primitive_offset;
    uint vertex_offset;
    uint primitive_count;
    uint vertex_count;
};

layout(set = 3, binding = 4, std430) readonly buffer MeshletIndirect
{
    RuntimeHeaderDecoded data[];
} indirect;

layout(set = 3, binding = 5, scalar) readonly buffer Indices16
{
    u16vec3 data[];
} indices16;

layout(set = 3, binding = 6, scalar) readonly buffer Positions
{
    vec3 data[];
} positions;

struct TexturedAttr
{
    uint normal;
    uint tangent;
    vec2 uv;
};

layout(set = 3, binding = 7, std430) readonly buffer TexturedAttrs
{
    TexturedAttr data[];
} attrs;

layout(input_attachment_index = 0, set = 3, binding = 0) uniform mediump subpassInput BaseColor;
layout(input_attachment_index = 1, set = 3, binding = 1) uniform mediump subpassInput Normal;
layout(input_attachment_index = 2, set = 3, binding = 2) uniform mediump subpassInput PBR;
layout(input_attachment_index = 3, set = 3, binding = 3) uniform subpassInput Depth;

layout(location = 0) out mediump vec3 FragColor;
layout(location = 0) in vec4 vClip;

layout(std430, push_constant) uniform Registers
{
    vec4 inverse_view_projection_col2;
    vec3 sun_direction;
    vec3 sun_color;
} registers;

rayQueryEXT GLOBAL_RAY_QUERY;
#include "rt_ray_query.h"

void main()
{
    float depth = subpassLoad(Depth).x;
    mediump vec3 N = subpassLoad(Normal).xyz * 2.0 - 1.0;
    mediump vec3 base_color = subpassLoad(BaseColor).rgb;

    // Reconstruct positions.
    vec4 clip = vClip + depth * registers.inverse_view_projection_col2;
    vec3 pos = clip.xyz / clip.w;

    pos += 0.001 * N;

    float ndotl = clamp(dot(N, registers.sun_direction), 0.0, 1.0);
    vec3 sampled_dir = ray_query_perturb_direction(registers.sun_direction, 0.01, pos);
    FragColor = 0.1 * ndotl * registers.sun_color * base_color * (0.1 + 0.9 * ray_query_sample_shadow(pos, sampled_dir, 0.0, 1000000.0));
}
