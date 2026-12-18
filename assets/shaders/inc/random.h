#ifndef RANDOM_H_
#define RANDOM_H_

// From: https://www.shadertoy.com/view/XlXcW4 with slight modifications.
const uint NOISE_PRIME = 1103515245u;

#define seed_t uvec3

float sample_blue_noise1(texture2DArray tex, uvec2 coord, uint samp, uint dim)
{
	// Pick some primes to sample at shifted offsets. Autocorrelation of blue noise falls off very quickly,
	// so this should be okay.
	return clamp(texelFetch(tex, ivec3(coord + ivec2(37, 17) * dim, samp) & ivec3(127, 127, 63), 0).x, 0.0, 0.9999);
}

vec2 sample_blue_noise2(texture2DArray tex, uvec2 coord, uint samp, uint dim)
{
	float r = sample_blue_noise1(tex, coord, samp, dim);
	float g = sample_blue_noise1(tex, coord, samp, dim + 1);
	return vec2(r, g);
}

seed_t random_init_seed(vec3 coord, uint frame_seed)
{
	seed_t seed = floatBitsToUint(coord);
	seed.x ^= frame_seed * NOISE_PRIME;
	return seed;
}

void random_iterate(inout seed_t seed)
{
	seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
	seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
	seed = ((seed >> 8u) ^ seed.yzx) * NOISE_PRIME;
}

float random1_iterate(inout seed_t seed)
{
	random_iterate(seed);
	return ldexp(float(bitfieldExtract(seed.x, 0, 16)), -16);
}

vec2 random2_iterate(inout seed_t seed)
{
	random_iterate(seed);
	return ldexp(vec2(bitfieldExtract(seed.x, 0, 16), bitfieldExtract(seed.x, 16, 16)), ivec2(-16));
}

vec3 random3_iterate(inout seed_t seed)
{
	random_iterate(seed);
	return ldexp(vec3(bitfieldExtract(seed.x, 0, 16),
					  bitfieldExtract(seed.x, 16, 16),
					  bitfieldExtract(seed.y, 0, 16)), ivec3(-16));
}

// Random value in [0, 1) range.
float random1(vec3 coord, uint frame_seed)
{
	seed_t seed = random_init_seed(coord, frame_seed);
	return random1_iterate(seed);
}

vec2 random2(vec3 coord, uint frame_seed)
{
	seed_t seed = random_init_seed(coord, frame_seed);
	return random2_iterate(seed);
}

vec3 random3(vec3 coord, uint frame_seed)
{
	seed_t seed = random_init_seed(coord, frame_seed);
	return random3_iterate(seed);
}

#endif