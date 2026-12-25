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
#include "common_renderer_data.hpp"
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
		get_wsi().set_backbuffer_format(BackbufferFormat::sRGB);
		EVENT_MANAGER_REGISTER_LATCH(ReSTIRApplication, on_device_created, on_device_destroyed, DeviceCreatedEvent);
		EVENT_MANAGER_REGISTER(ReSTIRApplication, on_key_pressed, KeyboardEvent);

		camera.look_at(vec3(8, 7, 8), vec3(0, 4, 0));
		camera.set_depth_range_infinite(0.01f);
		camera.set_fovy(1.2f);
	}

	bool on_key_pressed(const KeyboardEvent &e)
	{
		if (e.get_key_state() == KeyState::Pressed && e.get_key() == Key::R)
			sample_count = 0;
		return true;
	}

	enum
	{
		METHOD_DEBUG = 0,
		METHOD_RANDOM_HEMISPHERE,
		METHOD_SBTN,
		METHOD_RANDOM_HEMISPHERE_TEMPORAL,
		METHOD_RANDOM_AREA_TEMPORAL,
		METHOD_RESERVOIR,
		METHOD_COUNT
	};

	ImageHandle emissive, base_color, normal, depth;
	ImageHandle history_reservoir, temporal_reservoir, output_reservoir;

	ImageHandle outputs[METHOD_COUNT];
	BufferHandle geometry_buffer;
	BufferHandle material_buffer;

	void init_geometries(Device &device)
	{
		RTMaterial mat[2 + 8] = {};
		mat[0].base_color = vec3(1.0f);
		mat[0].emissive = vec3(0.0f);
		mat[1].base_color = vec3(1.0f);
		mat[1].emissive = vec3(10.0f);

		for (int i = 0; i < 8; i++)
		{
			float red = (i & 1) != 0;
			float green = (i & 2) != 0;
			float blue = (i & 4) != 0;

			mat[2 + i].base_color = vec3(red, green, blue);

			if (i < 3)
				mat[2 + i].emissive = 10.0f * vec3(red, green, blue) + 1.0f;
		}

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

				const float extent = 20.0f * 0.95f / 4.0f;
				geom.bb_min = vec3(pos_x - 0.5f * extent, 8.2f, pos_z - 0.5f * extent);
				geom.bb_max = vec3(pos_x + 0.5f * extent, 8.9f, pos_z + 0.5f * extent);

				geometries.push_back(geom);
			}
		}

		int material_index = 2;
		for (int z = -5; z <= 5; z += 5)
		{
			for (int x = -5; x <= 5; x += 5)
			{
				if (x == 0 && z == 0)
					continue;

				geom = {};
				geom.type = GEOMETRY_TYPE_SPHERE;
				geom.bb_min = vec3(x, 2, z) - vec3(0.5f);
				geom.bb_max = vec3(x, 2, z) + vec3(0.5f);
				geom.material_index = material_index++;
				geometries.push_back(geom);
			}
		}

		// Pillars for shadows.
		const vec3 pillar_extent = vec3(0.5f, 0.0f, 0.5f);
		geom = {};
		geom.material_index = 0;
		geom.type = GEOMETRY_TYPE_BOX;

		geom.bb_min = vec3(-2, 0.0f, -2) - pillar_extent;
		geom.bb_max = vec3(-2, 10.0f, -2) + pillar_extent;
		geometries.push_back(geom);

		geom.bb_min = vec3(+2, 0.0f, -2) - pillar_extent;
		geom.bb_max = vec3(+2, 10.0f, -2) + pillar_extent;
		geometries.push_back(geom);

		geom.bb_min = vec3(0, 0.0f, +1) - pillar_extent;
		geom.bb_max = vec3(0, 10.0f, +1) + pillar_extent;
		geometries.push_back(geom);

		bufinfo.size = geometries.size() * sizeof(RTGeometry);
		geometry_buffer = device.create_buffer(bufinfo, geometries.data());

		device.set_name(*geometry_buffer, "geometry-buffer");
		device.set_name(*material_buffer, "material-buffer");
	}

	void create_gbuffer(Device &device)
	{
		ImageCreateInfo info = ImageCreateInfo::render_target(1024, 1024, VK_FORMAT_R16G16B16A16_SFLOAT);
		info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		info.layout = ImageLayout::General;
		info.initial_layout = VK_IMAGE_LAYOUT_GENERAL;

		emissive = device.create_image(info);
		base_color = device.create_image(info);
		normal = device.create_image(info);
		info.format = VK_FORMAT_R32_SFLOAT;
		depth = device.create_image(info);

		device.set_name(*emissive, "emissive");
		device.set_name(*base_color, "base-color");
		device.set_name(*normal, "normal");
		device.set_name(*depth, "depth");
	}

	void create_reservoir(Device &device)
	{
		ImageCreateInfo info = ImageCreateInfo::render_target(1024, 1024, VK_FORMAT_R32G32B32A32_SFLOAT);
		info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		info.layout = ImageLayout::General;
		info.initial_layout = VK_IMAGE_LAYOUT_GENERAL;

		temporal_reservoir = device.create_image(info);
		output_reservoir = device.create_image(info);
		history_reservoir = device.create_image(info);

		device.set_name(*temporal_reservoir, "temporal-reservoir");
		device.set_name(*output_reservoir, "output-reservoir-0");
		device.set_name(*history_reservoir, "output-reservoir-1");

		auto cmd = device.request_command_buffer();

		cmd->clear_image(*temporal_reservoir, {});
		cmd->clear_image(*output_reservoir, {});
		cmd->clear_image(*history_reservoir, {});

		cmd->barrier(VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
					 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
					 VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

		device.submit(cmd);
	}

	void on_device_created(const DeviceCreatedEvent &e)
	{
		e.get_device().get_shader_manager().add_include_directory("builtin://shaders/inc");
		create_gbuffer(e.get_device());
		create_reservoir(e.get_device());

		ImageCreateInfo info = ImageCreateInfo::render_target(1024, 1024, VK_FORMAT_R32G32B32A32_SFLOAT);
		info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		info.layout = ImageLayout::General;
		info.initial_layout = VK_IMAGE_LAYOUT_GENERAL;

		auto cmd = e.get_device().request_command_buffer();

		for (auto &output : outputs)
		{
			output = e.get_device().create_image(info);
			cmd->clear_image(*output, {});
			e.get_device().set_name(*output, ("sampled-output-" + std::to_string(&output - outputs)).c_str());
		}

		cmd->barrier(VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
		             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
		             VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

		e.get_device().submit(cmd);

		init_geometries(e.get_device());
	}

	void on_device_destroyed(const DeviceCreatedEvent &)
	{
		for (auto &output : outputs)
			output.reset();
		geometry_buffer.reset();
		material_buffer.reset();
		base_color.reset();
		emissive.reset();
		normal.reset();
		depth.reset();

		temporal_reservoir.reset();
		output_reservoir.reset();
		history_reservoir.reset();
	}

	uint32_t seed = 0;
	uint32_t sample_count = 0;

	void render_frame(double, double)
	{
		auto &wsi = get_wsi();
		auto &device = wsi.get_device();

		camera.set_aspect(1.0f);
		context.set_camera(camera);

		auto cmd = device.request_command_buffer();

		cmd->set_storage_buffer(0, 0, *geometry_buffer);
		cmd->set_storage_buffer(0, 1, *material_buffer);

		cmd->barrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
					 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

		{
			cmd->set_program("assets://shaders/restir/trace_gbuffer.comp");
			cmd->set_storage_texture(1, 0, emissive->get_view());
			cmd->set_storage_texture(1, 1, base_color->get_view());
			cmd->set_storage_texture(1, 2, normal->get_view());
			cmd->set_storage_texture(1, 3, depth->get_view());

			struct Push
			{
				alignas(16) mat4 inv_view_projection;
				alignas(16) vec3 camera_position;
				alignas(8) vec2 inv_resolution;
				uint32_t num_geometries;
			} push = {};

			push.inv_view_projection = context.get_render_parameters().inv_view_projection;
			push.camera_position = context.get_render_parameters().camera_position;
			push.num_geometries = geometry_buffer->get_create_info().size / sizeof(RTGeometry);
			push.inv_resolution.x = 1.0f / float(depth->get_width());
			push.inv_resolution.y = 1.0f / float(depth->get_height());
			cmd->push_constants(&push, 0, sizeof(push));

			cmd->dispatch((depth->get_width() + 7) / 8, (depth->get_height() + 7) / 8, 1);
		}

		cmd->barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
		             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

		struct TracePush
		{
			alignas(16) mat4 inv_view_projection;
			alignas(16) vec3 camera_position;
			uint32_t num_samples;
			alignas(8) vec2 inv_resolution;
			uint32_t num_geometries;
			uint32_t seed;
			uint32_t sample_count;
		} trace_push = {};

		// Initial sampling + temporal reuse. (ReSTIR).
		{
			trace_push.inv_view_projection = context.get_render_parameters().inv_view_projection;
			trace_push.camera_position = context.get_render_parameters().camera_position;
			trace_push.num_geometries = geometry_buffer->get_create_info().size / sizeof(RTGeometry);
			trace_push.inv_resolution.x = 1.0f / float(depth->get_width());
			trace_push.inv_resolution.y = 1.0f / float(depth->get_height());
			trace_push.seed = seed++;
			cmd->push_constants(&trace_push, 0, sizeof(trace_push));

			cmd->set_program("assets://shaders/restir/init_restir.comp");

			cmd->set_storage_texture(1, 0, temporal_reservoir->get_view());
			cmd->set_texture(1, 1, history_reservoir->get_view());
			cmd->set_texture(1, 2, base_color->get_view());
			cmd->set_texture(1, 3, normal->get_view());
			cmd->set_texture(1, 4, depth->get_view());

			cmd->dispatch((depth->get_width() + 7) / 8, (depth->get_height() + 7) / 8, 1);
		}

		cmd->barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
					 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

		// Spatial ReSTIR.
		{
			trace_push.seed = seed++;
			cmd->push_constants(&trace_push, 0, sizeof(trace_push));

			cmd->set_program("assets://shaders/restir/spatial_restir.comp");
			cmd->set_storage_texture(1, 0, output_reservoir->get_view());
			cmd->set_texture(1, 1, temporal_reservoir->get_view());
			cmd->dispatch((depth->get_width() + 7) / 8, (depth->get_height() + 7) / 8, 1);
		}

		cmd->barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
					 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

		cmd->set_program("assets://shaders/restir/sample_gbuffer.comp");

		const struct
		{
			ImageView *view;
			uint32_t method;
			uint32_t num_samples;
			uint32_t offset_x;
			uint32_t offset_y;
			float scale;
		} runs[] = {
			{ &outputs[METHOD_DEBUG]->get_view(), METHOD_DEBUG, 0, 0, 0, 0.5f },
			//{ &outputs[METHOD_RANDOM_HEMISPHERE]->get_view(), METHOD_RANDOM_HEMISPHERE, 16, 512, 0, 0.5f },
			//{ &outputs[METHOD_SBTN]->get_view(), METHOD_SBTN, 16, 0, 512, 0.5f },
			//{ &outputs[METHOD_RANDOM_HEMISPHERE_TEMPORAL]->get_view(), METHOD_RANDOM_HEMISPHERE_TEMPORAL, 16, 512, 512, 0.5f },
			{ &outputs[METHOD_RANDOM_AREA_TEMPORAL]->get_view(), METHOD_RANDOM_AREA_TEMPORAL, 16, 1024, 0, 0.5f },
			{ &outputs[METHOD_RESERVOIR]->get_view(), METHOD_RESERVOIR, 1, 1024, 512, 0.5f },
		};

		cmd->set_texture(1, 1, *cmd->get_device().get_resource_manager().get_image_view_blocking(
			                 GRANITE_COMMON_RENDERER_DATA()->blue_noise_table));
		cmd->set_texture(1, 6, output_reservoir->get_view());

		trace_push.seed = seed++;
		trace_push.sample_count = sample_count;

		cmd->set_texture(1, 2, emissive->get_view());
		cmd->set_texture(1, 3, base_color->get_view());
		cmd->set_texture(1, 4, normal->get_view());
		cmd->set_texture(1, 5, depth->get_view());

		for (auto &run : runs)
		{
			trace_push.inv_resolution.x = 1.0f / float(run.view->get_view_width());
			trace_push.inv_resolution.y = 1.0f / float(run.view->get_view_height());
			trace_push.num_samples = run.num_samples;
			cmd->push_constants(&trace_push, 0, sizeof(trace_push));

			cmd->set_storage_texture(1, 0, *run.view);
			cmd->set_specialization_constant_mask(1);
			cmd->set_specialization_constant(0, run.method);
			cmd->dispatch((run.view->get_view_width() + 7) / 8, (run.view->get_view_height() + 7) / 8, 1);
			cmd->set_specialization_constant_mask(0);
		}

		cmd->barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
		             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

		cmd->begin_render_pass(device.get_swapchain_render_pass(SwapchainRenderPass::ColorOnly));

		for (auto &run : runs)
		{
			cmd->set_texture(0, 0, *run.view, StockSampler::LinearClamp);
			cmd->set_viewport({ float(run.offset_x), float(run.offset_y), float(run.view->get_view_width()) * run.scale, float(run.view->get_view_height()) * run.scale, 0, 1 });
			CommandBufferUtil::draw_fullscreen_quad(*cmd,
				"builtin://shaders/quad.vert", "builtin://shaders/blit.frag");
		}

		cmd->end_render_pass();
		device.submit(cmd);

		std::swap(output_reservoir, history_reservoir);
		sample_count++;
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
