#ifndef RT_RAY_QUERY_H_
#define RT_RAY_QUERY_H_

#include "../inc/two_component_normal.h"

// GLOBAL_RTAS and GLOBAL_RAY_QUERY should be declared somehow before including this file.
bool ray_query_resolve_material_uv(uint meshlet_index, uint prim_id, uint material_index, vec2 bary,
        out uint tex_index, out uint samp_index, out vec2 uv, out vec2 uv0, out vec2 uv1, out vec2 uv2)
{
    tex_index = bitfieldExtract(material_index,
            MESH_ASSET_MATERIAL_TEXTURE_INDEX_OFFSET,
            MESH_ASSET_MATERIAL_TEXTURE_INDEX_BITS);
    samp_index = bitfieldExtract(material_index, MESH_ASSET_MATERIAL_UV_CLAMP_OFFSET, 1);

    if ((material_index & MESH_ASSET_MATERIAL_BASE_COLOR_BIT) == 0)
        return false;

    RuntimeHeaderDecoded header = indirect.data[meshlet_index];
    uvec3 indices = uvec3(indices16.data[header.primitive_offset + prim_id]);

    uv0 = attrs.data[header.vertex_offset + indices.x].uv;
    uv1 = attrs.data[header.vertex_offset + indices.y].uv;
    uv2 = attrs.data[header.vertex_offset + indices.z].uv;
    uv = uv0 + (uv1 - uv0) * bary.x + (uv2 - uv0) * bary.y;
    return true;
}

// Could replace this with OMM in theory.
bool ray_query_alpha_test_meshlet(uint meshlet_index, uint prim_id, uint material_index, vec2 bary)
{
    uint tex_index, samp_index;
    vec2 uv, uv0, uv1, uv2;
    if (!ray_query_resolve_material_uv(meshlet_index, prim_id, material_index, bary, tex_index, samp_index, uv, uv0, uv1, uv2))
        return true;

    // TODO: Is it possible to do something smarter with LOD?
    float a = textureLod(nonuniformEXT(sampler2D(GLOBAL_IMAGES[tex_index], GLOBAL_SAMPLERS[samp_index])), uv, 0.0).a;
    return a > 0.5;
}

void ray_query_iterate_until_completion()
{
    while (rayQueryProceedEXT(GLOBAL_RAY_QUERY))
    {
        uint meshlet_index =
            rayQueryGetIntersectionInstanceCustomIndexEXT(GLOBAL_RAY_QUERY, false) * MESHLET_PAYLOAD_NUM_CHUNKS +
            rayQueryGetIntersectionGeometryIndexEXT(GLOBAL_RAY_QUERY, false);
        uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(GLOBAL_RAY_QUERY, false);

        // We culled out any AABB (and Granite won't use it).
        vec2 bary = rayQueryGetIntersectionBarycentricsEXT(GLOBAL_RAY_QUERY, false);
        uint material_index = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(GLOBAL_RAY_QUERY, false);

        if (ray_query_alpha_test_meshlet(meshlet_index, prim_id, material_index, bary))
            rayQueryConfirmIntersectionEXT(GLOBAL_RAY_QUERY);
    }
}

bool ray_query_sample_shadow(vec3 pos, vec3 dir, float tmin, float tmax)
{
    rayQueryInitializeEXT(GLOBAL_RAY_QUERY, GLOBAL_RTAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipAABBEXT,
            0x8 | 0x1 | 0x2, pos, tmin, dir, tmax);
    ray_query_iterate_until_completion();
    return rayQueryGetIntersectionTypeEXT(GLOBAL_RAY_QUERY, true) == gl_RayQueryCommittedIntersectionNoneEXT;
}

bool ray_query_sample_closest(vec3 pos, vec3 dir, float tmin, float tmax)
{
    rayQueryInitializeEXT(GLOBAL_RAY_QUERY, GLOBAL_RTAS, gl_RayFlagsSkipAABBEXT,
            0x8 | 0x1 | 0x2, pos, tmin, dir, tmax);
    ray_query_iterate_until_completion();
    return rayQueryGetIntersectionTypeEXT(GLOBAL_RAY_QUERY, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

float ray_query_sample_shadow_distance(vec3 pos, vec3 dir, float tmin, float tmax)
{
    rayQueryInitializeEXT(GLOBAL_RAY_QUERY, GLOBAL_RTAS, gl_RayFlagsSkipAABBEXT,
            0x8 | 0x1 | 0x2, pos, tmin, dir, tmax);
    ray_query_iterate_until_completion();

    if (rayQueryGetIntersectionTypeEXT(GLOBAL_RAY_QUERY, true) != gl_RayQueryCommittedIntersectionNoneEXT)
        return rayQueryGetIntersectionTEXT(GLOBAL_RAY_QUERY, true);
    else
        return -1.0;
}

#if 0
// TODO: Could be extended to normal + PBR + etc.
vec3 ray_query_sample_material(uint meshlet_index, uint prim_id, uint material_index, vec2 bary)
{
    uint tex_index, samp_index;
    vec2 uv, uv0, uv1, uv2;
    if (!ray_query_resolve_material_uv(meshlet_index, prim_id, material_index, bary, tex_index, samp_index, uv, uv0, uv1, uv2))
        return vec3(1.0);
    return textureLod(nonuniformEXT(sampler2D(GLOBAL_IMAGES[tex_index], GLOBAL_SAMPLERS[samp_index])), uv, 0.0).rgb;
}
#endif

#ifdef RAY_QUERY_MESHLET
// Extend as needed.
struct IntersectedMaterial
{
    vec3 base_color;
    vec2 mr;
};

IntersectedMaterial ray_query_sample_full_material(uint meshlet_index, uint prim_id, uint material_index, vec2 bary,
    vec3 pos0, vec3 pos1, vec3 pos2, out vec3 normal)
{
    uint tex_index, samp_index;
    vec2 uv, uv0, uv1, uv2;

    normal = normalize(cross(pos1 - pos0, pos2 - pos0));

    if (!ray_query_resolve_material_uv(meshlet_index, prim_id, material_index, bary, tex_index, samp_index, uv, uv0, uv1, uv2))
        return IntersectedMaterial(vec3(1.0), vec2(0.0));

    IntersectedMaterial mat;

    mat.base_color = textureLod(nonuniformEXT(sampler2D(GLOBAL_IMAGES[tex_index], GLOBAL_SAMPLERS[samp_index])), uv, 0.0).rgb;
    tex_index++;

    if ((material_index & MESH_ASSET_MATERIAL_NORMAL_BIT) != 0)
    {
        vec2 tangent_space = textureLod(nonuniformEXT(sampler2D(GLOBAL_IMAGES[tex_index], GLOBAL_SAMPLERS[samp_index])), uv, 0.0).rg * 2.0 - 1.0;
        tex_index++;

        mat2x3 tb = compute_tangent_space(pos0, pos1, pos2, uv0, uv1, uv2);
        normal = normalize(mat3(tb[0], tb[1], normal) * two_component_normal(tangent_space));
    }

    if ((material_index & MESH_ASSET_MATERIAL_METALLIC_ROUGHNESS_BIT) != 0)
        mat.mr = textureLod(nonuniformEXT(sampler2D(GLOBAL_IMAGES[tex_index], GLOBAL_SAMPLERS[samp_index])), uv, 0.0).bg;
    else
        mat.mr = vec2(0, 1);

    return mat;
}

struct RayIntersection
{
    vec3 world_position;
    vec3 world_normal;
    IntersectedMaterial mat;
};

RayIntersection ray_query_get_intersection()
{
    RayIntersection result;

    uint meshlet_index =
        rayQueryGetIntersectionInstanceCustomIndexEXT(GLOBAL_RAY_QUERY, true) * MESHLET_PAYLOAD_NUM_CHUNKS +
        rayQueryGetIntersectionGeometryIndexEXT(GLOBAL_RAY_QUERY, true);
    uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(GLOBAL_RAY_QUERY, true);

    // We culled out any AABB (and Granite won't use it).
    vec2 bary = rayQueryGetIntersectionBarycentricsEXT(GLOBAL_RAY_QUERY, true);
    uint material_index = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(GLOBAL_RAY_QUERY, true);

    // If this is a skinned mesh, we don't have to worry about saving the transformed vertices anywhere.
    // We also don't really care about normal maps or smooth normals since these are only used for reflections,
    // and we're not going to see that level of detail anyway.
    vec3 object_positions[3];
    vec3 normal;

    rayQueryGetIntersectionTriangleVertexPositionsEXT(GLOBAL_RAY_QUERY, true, object_positions);

    result.world_position = rayQueryGetWorldRayOriginEXT(GLOBAL_RAY_QUERY) + rayQueryGetWorldRayDirectionEXT(GLOBAL_RAY_QUERY) * rayQueryGetIntersectionTEXT(GLOBAL_RAY_QUERY, true);
    result.mat = ray_query_sample_full_material(meshlet_index, prim_id, material_index, bary,
        object_positions[0], object_positions[1], object_positions[2], normal);

    vec3 object_dir = rayQueryGetIntersectionObjectRayDirectionEXT(GLOBAL_RAY_QUERY, true);
    if (dot(normal, object_dir) > 0.0)
        normal = -normal;

    // We don't support non-uniform scale at the moment.
    // Otherwise we could transform each vertex position individually.
    mat4x3 object_to_world = rayQueryGetIntersectionObjectToWorldEXT(GLOBAL_RAY_QUERY, true);
    result.world_normal = normalize(object_to_world * vec4(normal, 0.0));

    return result;
}
#endif

#include "../inc/random.h"

vec3 ray_query_perturb_direction(vec3 dir, float cone_width, vec2 r)
{
    vec3 up = abs(dir.y) > 0.999 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec3 right = cone_width * normalize(cross(dir, up));
    up = cross(right, dir);

    // Do we need to consider importance sampling here?
    float radius = sqrt(r.x);
    float theta = (r.y - 0.5) * 3.1415628 * 2.0;
    float c = cos(theta) * radius;
    float s = sin(theta) * radius;

    mat3 m = mat3(dir, right, up);
    return m * vec3(1, c, s);
}

// Slight perturbation, used for soft sun shadows since the sun is not an infinitely small point.
vec3 ray_query_perturb_direction(vec3 dir, float cone_width, vec3 coord, uint frame_seed)
{
    return ray_query_perturb_direction(dir, cone_width, random2(coord, frame_seed));
}

vec3 ray_query_generate_hemisphere(vec3 normal, vec2 r)
{
    vec3 up = abs(normal.y) > 0.999 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec3 right = normalize(cross(normal, up));
    up = cross(right, normal);

    float angle = (r.x - 0.5) * 3.1415628 * 2.0;
    float cos_rotation = cos(angle);
    float sin_rotation = sin(angle);

    float n_align = sqrt(r.y);
    float radius = sqrt(1.0 - r.y);

    // Importance sampled towards normal.
    // The final incoming ambient light should scale by the PDF, so the terms should cancel.
    mat3 tbn = mat3(right, up, normal);
    return tbn * vec3(cos_rotation * radius, sin_rotation * radius, n_align);
}

vec3 ray_query_generate_hemisphere_uniform(vec3 normal, vec2 r)
{
    vec3 up = abs(normal.y) > 0.999 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec3 right = normalize(cross(normal, up));
    up = cross(right, normal);

    float angle = (r.x - 0.5) * 3.1415628 * 2.0;
    float cos_rotation = cos(angle);
    float sin_rotation = sin(angle);

    float n_align = r.y;
    float radius = sqrt(1.0 - r.y * r.y);

    // Importance sampled towards normal.
    // The final incoming ambient light should scale by the PDF, so the terms should cancel.
    mat3 tbn = mat3(right, up, normal);
    return tbn * vec3(cos_rotation * radius, sin_rotation * radius, n_align);
}

vec3 ray_query_sample_hemisphere_and_length(vec3 normal, out float dist_01, vec3 pos, uint frame_seed)
{
    vec3 r = random3(pos, frame_seed);

    // This seems to be up to taste.
    // Do we need to perturb this in a non-linear way perhaps?
    dist_01 = sqrt(r.z * 0.9999 + 0.0001);

    return ray_query_generate_hemisphere(normal, r.xy);
}

vec3 ray_query_sample_hemisphere(vec3 normal, vec3 pos, uint frame_seed)
{
    return ray_query_generate_hemisphere(normal, random2(pos, frame_seed));
}

vec3 ray_query_sample_hemisphere(vec3 normal, inout seed_t seed)
{
    return ray_query_generate_hemisphere(normal, random2_iterate(seed));
}

vec3 ray_query_sample_hemisphere_uniform(vec3 normal, inout seed_t seed)
{
    return ray_query_generate_hemisphere_uniform(normal, random2_iterate(seed));
}

#endif