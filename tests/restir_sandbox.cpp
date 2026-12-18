/* Copyright (c) 2026 Hans-Kristian Arntzen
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

#include "application.hpp"
#include "command_buffer.hpp"
#include "device.hpp"
#include "os_filesystem.hpp"
#include "muglm/muglm_impl.hpp"
#include "render_context.hpp"
#include "camera.hpp"
#include <string.h>

using namespace Granite;
using namespace Vulkan;

struct RTMaterial
{
	alignas(16) vec3 base_color;
	alignas(16) vec3 emissive;
};

enum GeometryType : uint32_t
{
	GEOMETRY_TYPE_BOX = 0,
	GEOMETRY_TYPE_SPHERE = 1
};

struct RTGeometry
{
	vec3 bb_min;
	GeometryType type;
	vec3 bb_max;
	uint32_t material_index;
};

static_assert(sizeof(RTMaterial) == 32, "Invalid RTMaterial size");
static_assert(sizeof(RTGeometry) == 32, "Invalid RTGeometry size");

struct ReSTIRApplication : Granite::Application, Granite::EventHandler
{
	ReSTIRApplication()
	{
		get_wsi().set_backbuffer_format(BackbufferFormat::UNORM);
		EVENT_MANAGER_REGISTER_LATCH(ReSTIRApplication, on_device_created, on_device_destroyed, DeviceCreatedEvent);

		camera.look_at(vec3(8, 7, 8), vec3(0));
		camera.set_depth_range_infinite(0.01f);
		camera.set_fovy(1.2f);
	}

	ImageHandle gbuffer;
	BufferHandle geometry_buffer;
	BufferHandle material_buffer;

	void init_geometries(Device &device)
	{
		RTMaterial mat[2] = {};
		mat[0].base_color = vec3(1.0f);
		mat[0].emissive = vec3(0.0f);
		mat[1].base_color = vec3(1.0f);
		mat[1].emissive = vec3(10.0f);

		BufferCreateInfo bufinfo = {};
		bufinfo.size = sizeof(mat);
		bufinfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		bufinfo.domain = BufferDomain::Device;
		material_buffer = device.create_buffer(bufinfo, mat);

		std::vector<RTGeometry> geometries;
		RTGeometry geom = {};

		// Boundary of the scene.
		geom = {};
		geom.type = GEOMETRY_TYPE_BOX;
		geom.bb_min = vec3(-10, 0, -10);
		geom.bb_max = vec3(10, 10, 10);
		geometries.push_back(geom);

		// Area light that fills the area.
		geom = {};
		geom.type = GEOMETRY_TYPE_BOX;
		geom.bb_min = vec3(-9.0f, 9.0f, -9.0f);
		geom.bb_max = vec3(9.0f, 9.9f, 9.0f);
		geom.material_index = 1;
		geometries.push_back(geom);

		// Add some blockers that should shadow the light.

		for (int z = 0; z < 4; z++)
		{
			for (int x = 0; x < 4; x++)
			{
				geom = {};
				geom.type = GEOMETRY_TYPE_BOX;

				float pos_x = 10.0f * (2.0f * (float(x) + 0.5f) / 4.0f - 1.0f);
				float pos_z = 10.0f * (2.0f * (float(z) + 0.5f) / 4.0f - 1.0f);

				const float extent = 20.0f * 0.90f / 4.0f;
				geom.bb_min = vec3(pos_x - 0.5f * extent, 8.0f, pos_z - 0.5f * extent);
				geom.bb_max = vec3(pos_x + 0.5f * extent, 8.1f, pos_z + 0.5f * extent);

				geometries.push_back(geom);
			}
		}

		for (int z = -5; z <= 5; z += 5)
		{
			for (int x = -5; x <= 5; x += 5)
			{
				if (x == 0 && z == 0)
					continue;

				geom = {};
				geom.type = GEOMETRY_TYPE_SPHERE;
				geom.bb_min = vec3(x, 2, z) - vec3(1.5f);
				geom.bb_max = vec3(x, 2, z) + vec3(1.5f);
				geometries.push_back(geom);
			}
		}

		bufinfo.size = geometries.size() * sizeof(RTGeometry);
		geometry_buffer = device.create_buffer(bufinfo, geometries.data());
	}

	void on_device_created(const DeviceCreatedEvent &e)
	{
		ImageCreateInfo info = ImageCreateInfo::render_target(512, 512, VK_FORMAT_A2B10G10R10_UNORM_PACK32);
		info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
		info.layout = ImageLayout::General;
		info.initial_layout = VK_IMAGE_LAYOUT_GENERAL;
		gbuffer = e.get_device().create_image(info);

		init_geometries(e.get_device());
	}

	void on_device_destroyed(const DeviceCreatedEvent &)
	{
		gbuffer.reset();
		geometry_buffer.reset();
		material_buffer.reset();
	}

	void render_frame(double, double elapsed_time)
	{
		auto &wsi = get_wsi();
		auto &device = wsi.get_device();

		camera.set_aspect(1.0f);
		context.set_camera(camera);

		auto cmd = device.request_command_buffer();

		cmd->set_program("assets://shaders/restir/sample_gbuffer.comp");
		cmd->set_storage_buffer(0, 0, *geometry_buffer);
		cmd->set_storage_buffer(0, 1, *material_buffer);

		struct Push
		{
			alignas(16) mat4 inv_view_projection;
			alignas(16) vec3 camera_position;
			alignas(8) vec2 inv_resolution;
			int num_geometries;
		} push = {};

		push.inv_view_projection = context.get_render_parameters().inv_view_projection;
		push.camera_position = context.get_render_parameters().camera_position;
		push.inv_resolution.x = 1.0f / float(gbuffer->get_width());
		push.inv_resolution.y = 1.0f / float(gbuffer->get_height());
		push.num_geometries = geometry_buffer->get_create_info().size / sizeof(RTGeometry);
		cmd->push_constants(&push, 0, sizeof(push));

		cmd->set_storage_texture(1, 0, gbuffer->get_view());

		cmd->barrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
		             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
		cmd->dispatch((gbuffer->get_width() + 7) / 8, (gbuffer->get_height() + 7) / 8, 1);
		cmd->barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
		             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

		cmd->begin_render_pass(device.get_swapchain_render_pass(SwapchainRenderPass::ColorOnly));
		cmd->set_texture(0, 0, gbuffer->get_view(), StockSampler::LinearClamp);
		cmd->set_viewport({ 0, 0, float(gbuffer->get_width()), float(gbuffer->get_height()), 0, 1 });
		CommandBufferUtil::draw_fullscreen_quad(*cmd,
			"builtin://shaders/quad.vert", "builtin://shaders/blit.frag");
		cmd->end_render_pass();
		device.submit(cmd);
	}

	FPSCamera camera;
	RenderContext context;
};

namespace Granite
{
Application *application_create(int, char **)
{
	GRANITE_APPLICATION_SETUP_FILESYSTEM();

	try
	{
		auto *app = new ReSTIRApplication();
		return app;
	}
	catch (const std::exception &e)
	{
		LOGE("application_create() threw exception: %s\n", e.what());
		return nullptr;
	}
}
}
