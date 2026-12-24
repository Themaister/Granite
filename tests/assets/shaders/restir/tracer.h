#ifndef TRACER_H_
#define TRACER_H_

#extension GL_EXT_spirv_intrinsics : require
spirv_instruction(set = "GLSL.std.450", id = 79) float spvNMin(float, float);
spirv_instruction(set = "GLSL.std.450", id = 80) float spvNMax(float, float);

struct Material
{
    vec3 base_color;
    int padding0;
    vec3 emissive;
    int padding1;
};

struct ShadingParameters
{
    vec3 base_color;
    vec3 emissive;
    vec3 normal;
};

const int GEOMETRY_TYPE_BOX = 0;
const int GEOMETRY_TYPE_SPHERE = 1;

struct Geometry
{
    vec3 bb_min;
    int type;
    vec3 bb_max;
    int material_index;
};

layout(set = 0, binding = 0) readonly buffer Geometries
{
    Geometry data[];
} geometry;

layout(set = 0, binding = 1) readonly buffer Materials
{
    Material data[];
} materials;

float max3(vec3 v)
{
    return spvNMax(spvNMax(v.x, v.y), v.z);
}

float min3(vec3 v)
{
    return spvNMin(spvNMin(v.x, v.y), v.z);
}

// Basic naive RT in software of basic shapes for testing purposes.
bool trace_box(vec3 pos, vec3 inv_dir, float tmax, vec3 bb_min, vec3 bb_max, out float t, out vec3 normal)
{
    vec3 target_min = mix(bb_min, bb_max, lessThan(inv_dir, vec3(0)));
    vec3 target_max = mix(bb_min, bb_max, greaterThanEqual(inv_dir, vec3(0)));
    bool inside = all(greaterThan(pos, bb_min)) && all(lessThan(pos, bb_max));

    vec3 start_intersects_t = (target_min - pos) * inv_dir;
    vec3 end_intersects_t = (target_max - pos) * inv_dir;

    float start_intersect_t = max3(start_intersects_t);
    float end_intersect_t = min3(end_intersects_t);

    // Robust against NaN.
    // There cannot be any intersection.
    bool valid_bounds = end_intersect_t >= start_intersect_t;
    if (!valid_bounds)
        return false;

    if (!inside && start_intersect_t < 0.0)
        return false;

    vec3 t_group;

    // When we start inside the box, the real intersection happens when we exit the box.
    if (inside)
    {
        t = end_intersect_t;
        t_group = end_intersects_t;
    }
    else
    {
        t = start_intersect_t;
        t_group = start_intersects_t;
    }

    // Robust against NaN.
    bool valid_hit = t <= tmax;
    if (!valid_hit)
        return false;

    if (t_group.x == t)
        normal = vec3(-sign(inv_dir.x), 0, 0);
    else if (t_group.y == t)
        normal = vec3(0, -sign(inv_dir.y), 0);
    else
        normal = vec3(0, 0, -sign(inv_dir.z));

    return true;
}

bool trace_sphere(vec3 pos, vec3 dir, float tmax, vec3 center, float radius, out float t, out vec3 normal)
{
    float a = dot(dir, dir);
    float b = 2.0 * dot(pos - center, dir);
    float c = dot(pos, pos) + dot(center, center) - 2.0 * dot(pos, center) - radius * radius;

    // Solve quadratic equation. There are better ways numerically, but whatever.
    float under_sqrt = b * b - 4.0 * a * c;

    // No real solution -> no hit.
    if (under_sqrt < 0.0)
        return false;

    float d = sqrt(under_sqrt) / (2.0 * a);
    float t_base = -b / (2.0 * a);

    float t0 = t_base - d;
    float t1 = t_base + d;

    if (t0 < 0.0 && t1 >= 0.0 && t1 <= tmax)
    {
        // We start inside the sphere. Normal goes towards center of sphere.
        vec3 hit_pos = pos + t1 * dir;
        normal = normalize(center - hit_pos);
        t = t1;
        return true;
    }

    if (t0 > 0.0 && t0 <= tmax)
    {
        vec3 hit_pos = pos + t0 * dir;
        normal = normalize(hit_pos - center);
        t = t0;
        return true;
    }

    return false;
}

bool trace_geometry(Geometry geom, vec3 pos, vec3 dir, vec3 inv_dir, float tmax, out float t, out ShadingParameters shading)
{
    vec3 normal = vec3(0);

    if (geom.type == GEOMETRY_TYPE_BOX)
    {
        if (!trace_box(pos, inv_dir, tmax, geom.bb_min, geom.bb_max, t, normal))
            return false;
    }
    else if (geom.type == GEOMETRY_TYPE_SPHERE)
    {
        vec3 center = 0.5 * (geom.bb_min + geom.bb_max);
        float radius = 0.5 * (geom.bb_max.x - geom.bb_min.x);
        if (!trace_sphere(pos, dir, tmax, center, radius, t, normal))
            return false;
    }
    else
    {
        return false;
    }

    Material mat = materials.data[geom.material_index];
    shading.normal = normal;
    shading.base_color = mat.base_color;
    shading.emissive = mat.emissive;
    return true;
}

bool trace_ray(vec3 pos, vec3 dir, float tmax, out float t, out ShadingParameters shading, int num_geometries, int ignore_index)
{
    bool has_hit = false;
    vec3 inv_dir = 1.0 / dir;

    // Brute force, no BVH.
    for (int i = 0; i < num_geometries; i++)
    {
    	if (i == ignore_index)
    		continue;

        Geometry geom = geometry.data[i];
        float hit_t;
        ShadingParameters hit_shading;
        if (trace_geometry(geom, pos, dir, inv_dir, tmax, hit_t, hit_shading))
        {
            has_hit = true;
            tmax = hit_t;
            shading = hit_shading;
        }
    }

    t = tmax;

    return has_hit;
}

#endif