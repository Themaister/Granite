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
    vec3 sun_direction;
    vec3 sun_color;
} registers;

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
    mediump vec3 N = subpassLoad(Normal).xyz * 2.0 - 1.0;
    mediump vec3 base_color = subpassLoad(BaseColor).rgb;

    // Reconstruct positions.
    vec4 clip = vClip + depth * registers.inverse_view_projection_col2;
    vec3 pos = clip.xyz / clip.w;

    pos += 0.001 * N;

    float ndotl = clamp(dot(N, registers.sun_direction), 0.0, 1.0);

    FragColor = 0.1 * ndotl * registers.sun_color * base_color * (0.1 + 0.9 * sample_shadow(pos));
}
