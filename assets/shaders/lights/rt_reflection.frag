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

layout(set = 2, binding = 0) uniform accelerationStructureEXT uRTAS;
layout(set = 2, binding = 1) uniform sampler uSamp[2];
layout(set = 1, binding = 0) uniform texture2D uImages[];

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
    vec3 camera_pos;
    vec3 sun_direction;
    vec3 sun_color;
} registers;

// Should be possible to move a lot of this out to common headers.

bool resolve_material_uv(uint meshlet_index, uint prim_id, uint material_index, vec2 bary,
        out uint tex_index, out uint samp_index, out vec2 uv)
{
    tex_index = bitfieldExtract(material_index,
            MESH_ASSET_MATERIAL_TEXTURE_INDEX_OFFSET,
            MESH_ASSET_MATERIAL_TEXTURE_INDEX_BITS);
    samp_index = bitfieldExtract(material_index, MESH_ASSET_MATERIAL_UV_CLAMP_OFFSET, 1);

    if ((material_index & MESH_ASSET_MATERIAL_BASE_COLOR_BIT) == 0)
        return false;

    RuntimeHeaderDecoded header = indirect.data[meshlet_index];
    uvec3 indices = uvec3(indices16.data[header.primitive_offset + prim_id]);

    vec2 uv0 = attrs.data[header.vertex_offset + indices.x].uv;
    vec2 uv1 = attrs.data[header.vertex_offset + indices.y].uv;
    vec2 uv2 = attrs.data[header.vertex_offset + indices.z].uv;
    uv = uv0 + (uv1 - uv0) * bary.x + (uv2 - uv0) * bary.y;
    return true;
}

// Could replace this with OMM in theory.
bool alpha_test_meshlet(uint meshlet_index, uint prim_id, uint material_index, vec2 bary)
{
    uint tex_index, samp_index;
    vec2 uv;
    if (!resolve_material_uv(meshlet_index, prim_id, material_index, bary, tex_index, samp_index, uv))
        return true;

    // TODO: Is it possible to do something smarter with LOD?
    float a = textureLod(nonuniformEXT(sampler2D(uImages[tex_index], uSamp[samp_index])), uv, 0.0).a;
    return a > 0.5;
}

vec3 sample_material(uint meshlet_index, uint prim_id, uint material_index, vec2 bary)
{
    uint tex_index, samp_index;
    vec2 uv;
    if (!resolve_material_uv(meshlet_index, prim_id, material_index, bary, tex_index, samp_index, uv))
        return vec3(1.0);
    return textureLod(nonuniformEXT(sampler2D(uImages[tex_index], uSamp[samp_index])), uv, 0.0).rgb;
}

rayQueryEXT ray_query;

float sample_shadow(vec3 pos)
{
    rayQueryInitializeEXT(ray_query, uRTAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipAABBEXT,
            0x8 | 0x1 | 0x2, pos, 0.0, registers.sun_direction, 10000000.0);

    while (rayQueryProceedEXT(ray_query))
    {
        uint meshlet_index =
        rayQueryGetIntersectionInstanceCustomIndexEXT(ray_query, false) * MESHLET_PAYLOAD_NUM_CHUNKS +
            rayQueryGetIntersectionGeometryIndexEXT(ray_query, false);
        uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(ray_query, false);

        // We culled out any AABB (and Granite won't use it).
        vec2 bary = rayQueryGetIntersectionBarycentricsEXT(ray_query, false);
        uint material_index = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(ray_query, false);

        if (alpha_test_meshlet(meshlet_index, prim_id, material_index, bary))
            rayQueryConfirmIntersectionEXT(ray_query);
    }

    return float(rayQueryGetIntersectionTypeEXT(ray_query, true) == gl_RayQueryCommittedIntersectionNoneEXT);
}

void main()
{
    float depth = subpassLoad(Depth).x;
    //mediump vec2 mr = subpassLoad(PBR).xy;
    //mediump vec4 base_color_ambient = subpassLoad(BaseColor);
    mediump vec3 N = subpassLoad(Normal).xyz * 2.0 - 1.0;

    // Reconstruct positions.
    vec4 clip = vClip + depth * registers.inverse_view_projection_col2;
    vec3 pos = clip.xyz / clip.w;

    // Very basic reflection setup for testing purposes.
    vec3 dir = normalize(reflect(normalize(pos - registers.camera_pos), N));

    // Don't allow any alpha blended materials here.
    rayQueryInitializeEXT(ray_query, uRTAS, gl_RayFlagsSkipAABBEXT, 0x8 | 0x1 | 0x2, pos, 0.001, dir, 10000000.0);

    while (rayQueryProceedEXT(ray_query))
    {
        uint meshlet_index =
            rayQueryGetIntersectionInstanceCustomIndexEXT(ray_query, false) * MESHLET_PAYLOAD_NUM_CHUNKS +
            rayQueryGetIntersectionGeometryIndexEXT(ray_query, false);
        uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(ray_query, false);

        // We culled out any AABB (and Granite won't use it).
        vec2 bary = rayQueryGetIntersectionBarycentricsEXT(ray_query, false);
        uint material_index = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(ray_query, false);

        if (alpha_test_meshlet(meshlet_index, prim_id, material_index, bary))
            rayQueryConfirmIntersectionEXT(ray_query);
    }

    // Rather than doing complicated shading here,
    // we could probably store primitive reference here and resolve the shading later.
    if (rayQueryGetIntersectionTypeEXT(ray_query, true) != gl_RayQueryCommittedIntersectionNoneEXT)
    {
        uint meshlet_index =
            rayQueryGetIntersectionInstanceCustomIndexEXT(ray_query, true) * MESHLET_PAYLOAD_NUM_CHUNKS +
            rayQueryGetIntersectionGeometryIndexEXT(ray_query, true);
        uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(ray_query, true);

        // We culled out any AABB (and Granite won't use it).
        vec2 bary = rayQueryGetIntersectionBarycentricsEXT(ray_query, true);
        uint material_index = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(ray_query, true);

        vec3 reflect_pos = pos + dir * rayQueryGetIntersectionTEXT(ray_query, true);
        vec3 base_color = sample_material(meshlet_index, prim_id, material_index, bary);

        // If this is a skinned mesh, we don't have to worry about saving the transformed vertices anywhere.
        // We also don't really care about normal maps or smooth normals since these are only used for reflections,
        // and we're not going to see that level of detail anyway.
        vec3 positions[3];
        rayQueryGetIntersectionTriangleVertexPositionsEXT(ray_query, true, positions);

        vec3 object_dir = rayQueryGetIntersectionObjectRayDirectionEXT(ray_query, true);
        vec3 normal = cross(positions[1] - positions[0], positions[2] - positions[0]);
        if (dot(normal, object_dir) > 0.0)
            normal = -normal;

        // We don't support non-uniform scale at the moment.
        // Otherwise we could transform each vertex position individually.
        mat4x3 object_to_world = rayQueryGetIntersectionObjectToWorldEXT(ray_query, true);
        normal = normalize(object_to_world * vec4(normal, 0.0));

        // Bias the ray start slightly away from the triangle so we don't get a false hit.
        // We don't use back-face culling here.
        reflect_pos += normal * 0.001;

        float ndotl = clamp(dot(normal, registers.sun_direction), 0.0, 1.0);

        // For testing purposes.
        FragColor = 0.1 * ndotl * registers.sun_color * (0.1 + 0.9 * sample_shadow(reflect_pos)) * base_color;
    }
    else
    {
        // This should already be handled by IBL somehow?
        FragColor = vec3(0.0);
    }
}
