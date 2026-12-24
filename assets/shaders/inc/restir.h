#ifndef RESTIR_H_
#define RESTIR_H_

// Loosely based on https://interplayoflight.wordpress.com/2023/12/17/a-gentler-introduction-to-restir/ and
// original ReSTIR paper.
#include "random.h"

struct Reservoir
{
	uvec2 samp;
	float W_y;
	float W_sum;
	float M;
};

struct ResolvedReservoir
{
	uvec2 samp;
	float W_y;
	float M;
};

Reservoir init_reservoir()
{
	return Reservoir(uvec2(0), 0.0, 0.0, 0.0);
}

bool update_reservoir(inout Reservoir reservoir, uvec2 samp, float w, float c, inout seed_t seed)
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

vec4 encode_reservoir(Reservoir reservoir)
{
	return vec4(uintBitsToFloat(reservoir.samp), reservoir.W_y, reservoir.M);
}

ResolvedReservoir decode_reservoir(vec4 encoded)
{
	return ResolvedReservoir(floatBitsToUint(encoded.xy), encoded.z, encoded.w);
}

#endif