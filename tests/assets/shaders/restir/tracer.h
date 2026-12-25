#ifndef TRACER_H_
#define TRACER_H_

#extension GL_EXT_spirv_intrinsics : require
spirv_instruction(set = "GLSL.std.450", id = 79) float spvNMin(float, float);
spirv_instruction(set = "GLSL.std.450", id = 80) float spvNMax(float, float);

const int CEILING_INDEX = 1;
const int SPHERE_INDEX = 18;

// For now, we have uniform distribution for the lights.
const float INV_P_LIGHTS = 4.0;

int pick_random_light(float r)
{
	int index = clamp(int(r * INV_P_LIGHTS), 0, int(INV_P_LIGHTS - 1.0));
	return index == 0 ? CEILING_INDEX : (SPHERE_INDEX + (index - 1));
}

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

vec3 reorient_normal(vec3 normal, vec3 tangent_space)
{
	vec3 up = abs(normal.y) > 0.999 ? vec3(0, 0, 1) : vec3(0, 1, 0);
	vec3 right = normalize(cross(normal, up));
	up = cross(right, normal);
	return mat3(right, up, normal) * tangent_space;
}

bool generate_sphere_sample(vec3 pos, vec3 center, float radius, vec2 r, out vec3 shadow_dir, out float tmax, out float inv_p)
{
	vec3 to_light = center - pos;

	float radius2 = radius * radius;
	float to_light_len2 = dot(to_light, to_light);

	// From PBRT v4. How to sample a sphere, section 6.2.4.
	// Only consider case where we're outside sphere.
	// Simplify the math a bit. No real need to compute alpha angles.
	if (to_light_len2 <= radius2)
		return false;

	float sin_theta_max2 = radius2 / to_light_len2;
	float min_cos_theta = sqrt(max(1.0 - sin_theta_max2, 0.0));

	// PBRTv4 adds extra checks for smaller angles and recomputes in terms of Taylor expansion,
	// but ignore that until it's a problem.

	// We can now sample a cone over spherical angles instead.
	// Sample uniformly between [min_cos_theta, 1.0].

	const float PI = 3.1415628;
	float angle = 2.0 * PI * (r.y - 0.5);
	float cos_angle = cos(angle);
	float sin_angle = sin(angle);
	float n_align = mix(min_cos_theta, 1.0, r.x);
	float cone_radius = sqrt(max(1.0 - n_align * n_align, 0.0));

	shadow_dir = reorient_normal(normalize(to_light), vec3(cos_angle * cone_radius, sin_angle * cone_radius, n_align));

	// We don't need to know exactly how long tmax to sphere surface is, we just need
	// a tmax that is guaranteed land somewhere inside the sphere.
	// That makes it a valid shadow ray.
	// We make the assumption that there are no occluders inside the sphere.
	// At maximum angle, we trace to the surface of the sphere.
	// At minimum angle, we need to ensure that tmax + radius >= length(to_center), which
	// is true, since tmax^2 + radius^2 + 2 * tmax * radius >= ||to_center||^2.
	tmax = sqrt(to_light_len2 - radius2);

	// Area of cone we're sampling in hemisphere terms.
	inv_p = 2.0 * PI * (1.0 - min_cos_theta);

	return true;
}

void generate_area_sample(vec3 pos, vec3 bb_min, vec3 bb_max, vec2 r, out vec3 shadow_dir, out float tmax, out float inv_p)
{
	vec2 light_extent = bb_max.xz - bb_min.xz;
	float light_area = light_extent.x * light_extent.y;
	vec2 light_pos_xz = mix(bb_min.xz, bb_max.xz, r);

	// Assume area lights always send light from bottom face.
	vec3 light_pos = vec3(light_pos_xz.x, bb_min.y, light_pos_xz.y);

	vec3 to_light = light_pos - pos;
	shadow_dir = normalize(to_light);
	tmax = length(to_light);

	// For area sampling of a flat surface, we pick an infinitesimal section p(X) * Area with probability p(X).
	// In the Monte Carlo integral, these cancel as we make the area slice
	// infinitely small.
	inv_p = light_area;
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

vec3 sampled_radiance(vec3 pos, vec3 normal, int geom_index, vec2 r, int num_shadow_geometries, out float inv_p)
{
	Geometry geom = geometry.data[geom_index];
	Material emissive = materials.data[geom.material_index];

	vec3 radiance = vec3(0.0);
	vec3 shadow_dir = vec3(0.0);
	float tmax = 0.0;
	inv_p = 0.0;

	if (geom.type == GEOMETRY_TYPE_BOX)
	{
		generate_area_sample(pos, geom.bb_min, geom.bb_max, r, shadow_dir, tmax, inv_p);
		float r_squared = tmax * tmax;
		float cos_emitter = clamp(dot(vec3(0, -1, 0), -shadow_dir), 0.0, 1.0);
		float cos_receiver = clamp(dot(normal, shadow_dir), 0.0, 1.0);
		radiance = emissive.emissive * (cos_emitter * cos_receiver / r_squared);
	}
	else if (geom.type == GEOMETRY_TYPE_SPHERE)
	{
		vec3 center = 0.5 * (geom.bb_min + geom.bb_max);
		float radius = 0.5 * (geom.bb_max.x - geom.bb_min.x);
		if (generate_sphere_sample(pos, center, radius, r, shadow_dir, tmax, inv_p))
		{
			float cos_receiver = clamp(dot(normal, shadow_dir), 0.0, 1.0);
			radiance = emissive.emissive * cos_receiver;
		}
	}

	if (num_shadow_geometries != 0 && any(notEqual(radiance, vec3(0.0))))
	{
		ShadingParameters shading;
		float t;

		if (trace_ray(pos, shadow_dir, tmax, t, shading, num_shadow_geometries, geom_index))
			radiance = vec3(0.0);
	}

	return radiance;
}

bool sampled_visibility(vec3 pos, vec3 normal, int geom_index, vec2 r, int num_shadow_geometries)
{
	Geometry geom = geometry.data[geom_index];
	Material emissive = materials.data[geom.material_index];

	vec3 shadow_dir = vec3(0.0);
	float tmax = 0.0;
	float inv_p = 0.0;
	bool visible = false;

	if (geom.type == GEOMETRY_TYPE_BOX)
	{
		generate_area_sample(pos, geom.bb_min, geom.bb_max, r, shadow_dir, tmax, inv_p);
		visible = true;
	}
	else if (geom.type == GEOMETRY_TYPE_SPHERE)
	{
		vec3 center = 0.5 * (geom.bb_min + geom.bb_max);
		float radius = 0.5 * (geom.bb_max.x - geom.bb_min.x);
		visible = generate_sphere_sample(pos, center, radius, r, shadow_dir, tmax, inv_p);
	}

	if (visible)
	{
		ShadingParameters shading;
		float t;
		if (trace_ray(pos, shadow_dir, tmax, t, shading, num_shadow_geometries, geom_index))
			visible = false;
	}

	return visible;
}


#endif