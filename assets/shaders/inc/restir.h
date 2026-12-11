#ifndef RESTIR_H_
#define RESTIR_H_

// Loosely based on https://interplayoflight.wordpress.com/2023/12/17/a-gentler-introduction-to-restir/ and
// original ReSTIR paper.
#include "random.h"

struct Reservoir
{
	vec3 dir;
	float W_y;
	float W_sum;
	float M;
};

struct ResolvedReservoir
{
	vec3 dir;
	float W_y;
	float M;
};

Reservoir init_reservoir()
{
	return Reservoir(vec3(0.0), 0.0, 0.0, 0.0);
}

bool update_reservoir(inout Reservoir reservoir, vec3 dir, float w, float c, inout seed_t seed)
{
	reservoir.W_sum += w;
	reservoir.M += c;
	bool ret = false;

	if (random1_iterate(seed) < w / reservoir.W_sum)
	{
		reservoir.dir = dir;
		ret = true;
	}

	return ret;
}

bool is_reservoir_valid(Reservoir reservoir)
{
	return any(notEqual(reservoir.dir, vec3(0.0)));
}

bool is_reservoir_valid(ResolvedReservoir reservoir)
{
	return any(notEqual(reservoir.dir, vec3(0.0)));
}

uint pack_a2bgr10(vec3 v)
{
	ivec3 quantized = ivec3(round(clamp(v, vec3(-1.0), vec3(1.0)) * vec3(511.0))) & ivec3(1023);
	return (quantized.b << 20) | (quantized.g << 10) | (quantized.r << 0);
}

vec3 unpack_a2bgr10(uint v)
{
	int r = bitfieldExtract(int(v), 0, 10);
	int g = bitfieldExtract(int(v), 10, 10);
	int b = bitfieldExtract(int(v), 20, 10);
	return vec3(r, g, b) / 511.0;
}

uvec2 encode_reservoir(Reservoir reservoir)
{
	uint dir = pack_a2bgr10(reservoir.dir);
	uint wm = packHalf2x16(vec2(reservoir.W_y, reservoir.M));
	return uvec2(dir, wm);
}

ResolvedReservoir decode_reservoir(uvec2 encoded)
{
	vec3 dir = unpack_a2bgr10(encoded.x);
	vec2 wm = unpackHalf2x16(encoded.y);
	return ResolvedReservoir(dir, wm.x, wm.y);
}

#endif