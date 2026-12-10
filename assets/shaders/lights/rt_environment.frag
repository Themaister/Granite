#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int8 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_ray_flags_primitive_culling : require
#extension GL_EXT_ray_tracing_position_fetch : require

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

struct TexturedAttr
{
    uint normal;
    uint tangent;
    vec2 uv;
};

layout(set = 3, binding = 6, std430) readonly buffer TexturedAttrs
{
    TexturedAttr data[];
} attrs;

rayQueryEXT GLOBAL_RAY_QUERY;
#include "rt_ray_query.h"

// The random rays we pick are already weighted towards N, so the importance sampling terms should cancel out
// the N-dot-L in lighting formula.
#define COSINE_HEMISPHERE_PRE_WEIGHTED
#include "lighting.h"

layout(input_attachment_index = 0, set = 3, binding = 0) uniform mediump subpassInput BaseColor;
layout(input_attachment_index = 1, set = 3, binding = 1) uniform mediump subpassInput Normal;
layout(input_attachment_index = 2, set = 3, binding = 2) uniform mediump subpassInput PBR;
layout(input_attachment_index = 3, set = 3, binding = 3) uniform subpassInput Depth;

layout(location = 0) out mediump vec3 FragColor;
layout(location = 0) in vec4 vClip;

layout(std430, push_constant) uniform Registers
{
    vec4 inverse_view_projection_col2;
    vec3 camera_pos;
    vec3 camera_front;
    vec3 environment_color; // Replace with cubemap.
    uint frame_seed;
} registers;

void main()
{
    float depth = subpassLoad(Depth).x;
    mediump vec2 mr = subpassLoad(PBR).xy;
    mediump vec4 base_color_ambient = subpassLoad(BaseColor);
    mediump vec3 N = normalize(subpassLoad(Normal).xyz * 2.0 - 1.0);

    // Reconstruct positions.
    vec4 clip = vClip + depth * registers.inverse_view_projection_col2;
    vec3 pos = clip.xyz / clip.w;

    pos += 0.001 * N;
    mediump vec3 light = vec3(0.0);

    const int SAMPLES = 10;

    for (int i = 0; i < SAMPLES; i++)
    {
        // It should be possible to use ReSTIR here to pick a more suitable ray direction?
        vec3 dir = ray_query_sample_hemisphere(N, pos, registers.frame_seed + i * 2314243234);

        bool in_light = ray_query_sample_shadow(pos, dir, 0.0, 1e6);

        if (in_light)
        {
            light += compute_lighting(base_color_ambient.rgb, N, mr.x, mr.y, 1.0, 1.0,
                    pos, registers.camera_pos, registers.camera_front, dir, registers.environment_color);
        }
    }

    light /= float(SAMPLES);

    FragColor = light;

#if 0
    rayQueryInitializeEXT(GLOBAL_RAY_QUERY, GLOBAL_RTAS, gl_RayFlagsSkipAABBEXT,
            0x8 | 0x1 | 0x2, pos, 0.001, dir, 10000000.0);
    ray_query_iterate_until_completion();

    // Very basic reflection setup for testing purposes.
    vec3 dir = normalize(reflect(normalize(pos - registers.camera_pos), N));

    // we could probably store primitive reference here and resolve the shading later.
    if (rayQueryGetIntersectionTypeEXT(GLOBAL_RAY_QUERY, true) != gl_RayQueryCommittedIntersectionNoneEXT)
    {
        uint meshlet_index =
            rayQueryGetIntersectionInstanceCustomIndexEXT(GLOBAL_RAY_QUERY, true) * MESHLET_PAYLOAD_NUM_CHUNKS +
            rayQueryGetIntersectionGeometryIndexEXT(GLOBAL_RAY_QUERY, true);
        uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(GLOBAL_RAY_QUERY, true);

        // We culled out any AABB (and Granite won't use it).
        vec2 bary = rayQueryGetIntersectionBarycentricsEXT(GLOBAL_RAY_QUERY, true);
        uint material_index = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(GLOBAL_RAY_QUERY, true);

        vec3 reflect_pos = pos + dir * rayQueryGetIntersectionTEXT(GLOBAL_RAY_QUERY, true);
        vec3 base_color = ray_query_sample_material(meshlet_index, prim_id, material_index, bary);

        // If this is a skinned mesh, we don't have to worry about saving the transformed vertices anywhere.
        // We also don't really care about normal maps or smooth normals since these are only used for reflections,
        // and we're not going to see that level of detail anyway.
        vec3 positions[3];
        rayQueryGetIntersectionTriangleVertexPositionsEXT(GLOBAL_RAY_QUERY, true, positions);

        vec3 object_dir = rayQueryGetIntersectionObjectRayDirectionEXT(GLOBAL_RAY_QUERY, true);
        vec3 normal = cross(positions[1] - positions[0], positions[2] - positions[0]);
        if (dot(normal, object_dir) > 0.0)
            normal = -normal;

        // We don't support non-uniform scale at the moment.
        // Otherwise we could transform each vertex position individually.
        mat4x3 object_to_world = rayQueryGetIntersectionObjectToWorldEXT(GLOBAL_RAY_QUERY, true);
        normal = normalize(object_to_world * vec4(normal, 0.0));

        // Bias the ray start slightly away from the triangle so we don't get a false hit.
        // We don't use back-face culling here.
        reflect_pos += normal * 0.001;

        float ndotl = clamp(dot(normal, registers.sun_direction), 0.0, 1.0);

        // For testing purposes.
        FragColor = 0.1 * ndotl * registers.sun_color *
            (0.1 + 0.9 * ray_query_sample_shadow(reflect_pos, registers.sun_direction, 0.0, 1000000.0)) * base_color;
    }
    else
    {
        // This should already be handled by IBL somehow?
        FragColor = vec3(0.0);
    }
#endif
}
