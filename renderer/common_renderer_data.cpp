/* Copyright (c) 2017-2026 Hans-Kristian Arntzen
 *
 * Permission is hereby granted, free of charge, to any person obtaining
 * a copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 * IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
 * CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */

#include "common_renderer_data.hpp"
#include "mesh_util.hpp"
#include "muglm/muglm_impl.hpp"
#include <random>

#if 0
#include "stb_image.h"
#include "memory_mapped_texture.hpp"
#endif

namespace Granite
{
#if 0
static void generate_blue_noise_gtx(Filesystem *fs)
{
	Vulkan::MemoryMappedTexture tex;
	tex.set_2d(VK_FORMAT_R16_UNORM, 128, 128, 64, 1);
	if (!tex.map_write(*fs, "builtin://textures/blue/blue_stbn.gtx"))
		abort();

	std::mt19937 rnd(0);

	constexpr int Layers = 64;
	constexpr int Height = 128;
	constexpr int Width = 128;

	for (int layer = 0; layer < Layers; layer++)
	{
		char path[1024];
		snprintf(path, sizeof(path), "/tmp/STBN/stbn_scalar_2Dx1Dx1D_128x128x64x1_%u.png", layer);
		int w, h, c;
		auto *data = stbi_load(path, &w, &h, &c, 1);
		if (!data)
			abort();

		if (w != Width || h != Height)
			abort();

		// Add some dither in the LSBs to make sure that we don't get weird diffraction patterns when sampling a hemisphere.
		// Clamp to 0xfffe instead of 0xffff to make sure the distribution is [0, 1), and not [0, 1].
		for (int y = 0; y < Height; y++)
			for (int x = 0; x < Width; x++)
				*tex.get_layout().data_2d<uint16_t>(x, y, layer) = clamp(data[c * (y * w + x) + 0] * 0x0101 + (int(rnd() & 0xff) - 0x80), 0, 0xfffe);

		stbi_image_free(data);
	}
}
#endif

void CommonRendererData::initialize_static_assets(AssetManager *iface, Filesystem *fs)
{
	LOGI("Initializing static assets.\n");
	brdf_tables = iface->register_asset(*fs, "builtin://textures/ibl_brdf_lut.gtx", AssetClass::ImageZeroable,
	                                    AssetManager::persistent_prio());

#if 0
	generate_blue_noise_gtx(fs);
#endif

	blue_noise_table = iface->register_asset(*fs, "builtin://textures/blue/blue_stbn.gtx", AssetClass::ImageZeroable,
	                                         AssetManager::persistent_prio());
}
}
