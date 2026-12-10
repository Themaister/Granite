#ifndef RT_RAY_QUERY_H_
#define RT_RAY_QUERY_H_

// GLOBAL_RTAS and GLOBAL_RAY_QUERY should be declared somehow before including this file.
bool ray_query_resolve_material_uv(uint meshlet_index, uint prim_id, uint material_index, vec2 bary,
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
bool ray_query_alpha_test_meshlet(uint meshlet_index, uint prim_id, uint material_index, vec2 bary)
{
    uint tex_index, samp_index;
    vec2 uv;
    if (!ray_query_resolve_material_uv(meshlet_index, prim_id, material_index, bary, tex_index, samp_index, uv))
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

// TODO: Could be extended to normal + PBR + etc.
vec3 ray_query_sample_material(uint meshlet_index, uint prim_id, uint material_index, vec2 bary)
{
    uint tex_index, samp_index;
    vec2 uv;
    if (!ray_query_resolve_material_uv(meshlet_index, prim_id, material_index, bary, tex_index, samp_index, uv))
        return vec3(1.0);
    return textureLod(nonuniformEXT(sampler2D(GLOBAL_IMAGES[tex_index], GLOBAL_SAMPLERS[samp_index])), uv, 0.0).rgb;
}

// From: https://www.shadertoy.com/view/XlXcW4 with slight modifications.
const uint NOISE_PRIME = 1103515245u;

// Random value in [0, 1) range.
vec2 random2(vec3 coord, uint frame_seed)
{
    uvec3 seed = floatBitsToUint(coord);
    seed.x ^= frame_seed * NOISE_PRIME;

    seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
    seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
    seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
    return ldexp(vec2(bitfieldExtract(seed.x, 0, 16), bitfieldExtract(seed.x, 16, 16)), ivec2(-16));
}

vec3 random3(vec3 coord, uint frame_seed)
{
    uvec3 seed = floatBitsToUint(coord);
    seed.x ^= frame_seed * NOISE_PRIME;

    seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
    seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
    seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
    return ldexp(vec3(bitfieldExtract(seed.x, 0, 16),
                      bitfieldExtract(seed.x, 16, 16),
                      bitfieldExtract(seed.y, 0, 16)), ivec3(-16));
}

// Slight perturbation, used for soft sun shadows since the sun is not an infinitely small point.
vec3 ray_query_perturb_direction(vec3 dir, float cone_width, vec3 coord, uint frame_seed)
{
    vec3 up = dir.y > 0.999 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec3 right = cone_width * normalize(cross(dir, up));
    up = cross(right, dir);

    // Do we need to consider importance sampling here?
    vec2 r = random2(coord, frame_seed);
    float radius = sqrt(r.x);
    float theta = (r.y - 0.5) * 3.1415628 * 2.0;
    float c = cos(theta) * radius;
    float s = sin(theta) * radius;

    mat3 m = mat3(dir, right, up);
    return m * vec3(1, c, s);
}

vec3 ray_query_sample_hemisphere_and_length(vec3 normal, out float dist_01, vec3 pos, uint frame_seed)
{
    vec3 up = normal.y > 0.999 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec3 right = normalize(cross(normal, up));
    up = cross(right, normal);

    vec3 r = random3(pos, frame_seed);

    float angle = (r.x - 0.5) * 3.1415628 * 2.0;
    float cos_rotation = cos(angle);
    float sin_rotation = sin(angle);

    float radius_squared = r.y;
    float radius = sqrt(radius_squared);

    // This seems to be up to taste.
    // Do we need to perturb this in a non-linear way perhaps?
    dist_01 = sqrt(r.z * 0.99 + 0.01);

    // Importance sampled towards normal.
    // The final incoming ambient light should scale by the PDF, so the terms should cancel.
    mat3 tbn = mat3(right, up, normal);
    return tbn * vec3(cos_rotation * radius, sin_rotation * radius, sqrt(1.0 - radius_squared));
}

vec3 ray_query_sample_hemisphere(vec3 normal, vec3 pos, uint frame_seed)
{
    vec3 up = normal.y > 0.999 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec3 right = normalize(cross(normal, up));
    up = cross(right, normal);

    vec2 r = random2(pos, frame_seed);

    float angle = (r.x - 0.5) * 3.1415628 * 2.0;
    float cos_rotation = cos(angle);
    float sin_rotation = sin(angle);

    float radius_squared = r.y;
    float radius = sqrt(radius_squared);

    // Importance sampled towards normal.
    // The final incoming ambient light should scale by the PDF, so the terms should cancel.
    mat3 tbn = mat3(right, up, normal);
    return tbn * vec3(cos_rotation * radius, sin_rotation * radius, sqrt(1.0 - radius_squared));
}


#endif