#ifndef RESTIR_H_
#define RESTIR_H_

// Loosely based on https://interplayoflight.wordpress.com/2023/12/17/a-gentler-introduction-to-restir/ and
// original ReSTIR paper.
#include "random.h"

struct Reservoir
{
	uint samp;
	float W_y;
	float W_sum;
	float M;
};

struct ResolvedReservoir
{
	uint samp;
	float W_y;
	float M;
};

Reservoir init_reservoir()
{
	return Reservoir(0, 0.0, 0.0, 0.0);
}

bool update_reservoir(inout Reservoir reservoir, uint samp, float w, float c, inout seed_t seed)
{
	reservoir.W_sum += w;
	reservoir.M += c;
	bool ret = false;

	if (random1_iterate(seed) < w / reservoir.W_sum)
	{
		reservoir.samp = samp;
		ret = true;
	}

	return ret;
}

bool is_reservoir_valid(Reservoir reservoir)
{
	return reservoir.M > 0.0;
}

bool is_reservoir_valid(ResolvedReservoir reservoir)
{
	return reservoir.M > 0.0;
}

uint pack_direction(vec3 v)
{
	ivec3 quantized = ivec3(round(clamp(v, vec3(-1.0), vec3(1.0)) * vec3(511.0))) & ivec3(1023);
	return (quantized.b << 20) | (quantized.g << 10) | (quantized.r << 0);
}

vec3 unpack_direction(uint v)
{
	int r = bitfieldExtract(int(v), 0, 10);
	int g = bitfieldExtract(int(v), 10, 10);
	int b = bitfieldExtract(int(v), 20, 10);
	return vec3(r, g, b) / 511.0;
}

#if 0
uvec2 encode_reservoir(Reservoir reservoir)
{
	uint wm = packHalf2x16(vec2(reservoir.W_y, reservoir.M));
	return uvec2(reservoir.samp, wm);
}

ResolvedReservoir decode_reservoir(uvec2 encoded)
{
	vec2 wm = unpackHalf2x16(encoded.y);
	return ResolvedReservoir(encoded.x, wm.x, wm.y);
}
#else
vec4 encode_reservoir(Reservoir reservoir)
{
	return vec4(unpackUnorm2x16(reservoir.samp), reservoir.W_y, reservoir.M);
}

ResolvedReservoir decode_reservoir(vec4 encoded)
{
	return ResolvedReservoir(packUnorm2x16(encoded.xy), encoded.z, encoded.w);
}
#endif

#endif