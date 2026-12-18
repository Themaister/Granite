#ifndef TWO_COMPONENT_NORMAL_H_
#define TWO_COMPONENT_NORMAL_H_

mediump vec3 two_component_normal(mediump vec2 N)
{
	return vec3(N, sqrt(max(1.0 - dot(N, N), 0.0)));
}

mat2x3 compute_tangent_space(vec3 pos0, vec3 pos1, vec3 pos2, vec2 uv0, vec2 uv1, vec2 uv2)
{
	// From https://terathon.com/blog/tangent-space.html
	// I think this is the formulation that mikktspace uses as well.
	vec3 q1 = pos1 - pos0;
	vec3 q2 = pos2 - pos0;
	vec2 st1 = uv1 - uv0;
	vec2 st2 = uv2 - uv0;

	float det = sign(st1.x * st2.y - st2.x * st1.y);
	vec3 tangent = st2.y * q1 - st1.y * q2;
	vec3 binormal = st1.x * q2 - st2.x * q1;
	tangent *= det;
	binormal *= det;
	return mat2x3(normalize(tangent), normalize(binormal));
}

#endif
