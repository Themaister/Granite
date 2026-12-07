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

float ray_query_sample_shadow(vec3 pos, vec3 dir, float tmax)
{
    rayQueryInitializeEXT(GLOBAL_RAY_QUERY, GLOBAL_RTAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipAABBEXT,
            0x8 | 0x1 | 0x2, pos, 0.0, dir, tmax);
    ray_query_iterate_until_completion();
    return float(rayQueryGetIntersectionTypeEXT(GLOBAL_RAY_QUERY, true) == gl_RayQueryCommittedIntersectionNoneEXT);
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

#endif