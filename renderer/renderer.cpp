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

#define NOMINMAX
#include "renderer.hpp"
#include "device.hpp"
#include "render_context.hpp"
#include "sprite.hpp"
#include "lights/clusterer.hpp"
#include "lights/volumetric_fog.hpp"
#include "lights/volumetric_diffuse.hpp"
#include "render_parameters.hpp"
#include "global_managers.hpp"
#include "common_renderer_data.hpp"
#include "rapidjson_wrapper.hpp"
#include <string.h>

using namespace Vulkan;
using namespace Util;

enum GlobalDescriptorSetBindings
{
	BINDING_GLOBAL_TRANSFORM = 0,
	BINDING_GLOBAL_RENDER_PARAMETERS = 1,

	BINDING_GLOBAL_VOLUMETRIC_DIFFUSE_PARAMETERS = 2,
	BINDING_GLOBAL_VOLUMETRIC_FOG_PARAMETERS = 3,

	BINDING_GLOBAL_BRDF_TABLE = 4,
	BINDING_GLOBAL_DIRECTIONAL_SHADOW = 5,
	BINDING_GLOBAL_AMBIENT_OCCLUSION = 6,
	BINDING_GLOBAL_VOLUMETRIC_FOG = 7,

	BINDING_GLOBAL_CLUSTERER_PARAMETERS = 8,
	BINDING_GLOBAL_CLUSTER_TRANSFORM = 9,
	BINDING_GLOBAL_CLUSTER_BITMASK = 10,
	BINDING_GLOBAL_CLUSTER_RANGE = 11,
	BINDING_GLOBAL_CLUSTER_BITMASK_DECAL = 12,
	BINDING_GLOBAL_CLUSTER_RANGE_DECAL = 13,

	BINDING_GLOBAL_LINEAR_SAMPLER = 14,
	BINDING_GLOBAL_SHADOW_SAMPLER = 15,
	BINDING_GLOBAL_GEOMETRY_SAMPLER_WRAP = 16,
	BINDING_GLOBAL_GEOMETRY_SAMPLER_CLAMP = 17,

	BINDING_GLOBAL_VOLUMETRIC_DIFFUSE_FALLBACK_VOLUME = 18,

	BINDING_GLOBAL_SCENE_NODE_TRANSFORMS = 19,
	BINDING_GLOBAL_SCENE_NODE_AABBS = 20,
	BINDING_GLOBAL_SCENE_OCCLUSION_STATE = 21,
	BINDING_GLOBAL_SCENE_TASK_BUFFER = 22,
	BINDING_GLOBAL_SCENE_MESHLET_HEADER_BUFFER = 23,
	BINDING_GLOBAL_SCENE_MESHLET_STREAM_HEADER_BUFFER = 24,
	BINDING_GLOBAL_SCENE_MESHLET_PAYLOAD_BUFFER = 25,
	BINDING_GLOBAL_SCENE_MESHLET_CLUSTER_BOUNDS = 26,
	BINDING_GLOBAL_SCENE_MESHLET_HIZ = 27,
	BINDING_GLOBAL_SCENE_NODE_PREV_TRANSFORMS = 28,
};

namespace Granite
{
void RendererSuite::set_renderer(Type type, RendererHandle handle)
{
	handles[Util::ecast(type)] = std::move(handle);
}

Renderer &RendererSuite::get_renderer(Type type)
{
	return *handles[Util::ecast(type)];
}

const Renderer &RendererSuite::get_renderer(Type type) const
{
	return *handles[Util::ecast(type)];
}

void RendererSuite::promote_read_write_cache_to_read_only()
{
	for (auto &renderer : handles)
		if (renderer)
			renderer->promote_read_write_cache_to_read_only();
}

void RendererSuite::set_default_renderers()
{
	set_renderer(Type::ForwardOpaque, Util::make_handle<Renderer>(RendererType::GeneralForward, nullptr));
	set_renderer(Type::ForwardTransparent, Util::make_handle<Renderer>(RendererType::GeneralForward, nullptr));
	set_renderer(Type::ShadowDepthPositionalPCF, Util::make_handle<Renderer>(RendererType::DepthOnly, nullptr));
	set_renderer(Type::ShadowDepthDirectionalPCF, Util::make_handle<Renderer>(RendererType::DepthOnly, nullptr));
	set_renderer(Type::ShadowDepthDirectionalFallbackPCF, Util::make_handle<Renderer>(RendererType::DepthOnly, nullptr));
	set_renderer(Type::ShadowDepthDirectionalVSM, Util::make_handle<Renderer>(RendererType::DepthOnly, nullptr));
	set_renderer(Type::ShadowDepthPositionalVSM, Util::make_handle<Renderer>(RendererType::DepthOnly, nullptr));
	set_renderer(Type::PrepassDepth, Util::make_handle<Renderer>(RendererType::DepthOnly, nullptr));
	set_renderer(Type::MotionVector, Util::make_handle<Renderer>(RendererType::MotionVector, nullptr));
	set_renderer(Type::Deferred, Util::make_handle<Renderer>(RendererType::GeneralDeferred, nullptr));
}

void RendererSuite::update_mesh_rendering_options(const RenderContext &context, const Config &config)
{
	get_renderer(Type::ShadowDepthDirectionalPCF).set_mesh_renderer_options(0);
	get_renderer(Type::ShadowDepthDirectionalFallbackPCF).set_mesh_renderer_options(0);
	get_renderer(Type::ShadowDepthPositionalPCF).set_mesh_renderer_options(0);
	get_renderer(Type::ShadowDepthDirectionalVSM).set_mesh_renderer_options(Renderer::SHADOW_VSM_BIT);
	get_renderer(Type::ShadowDepthPositionalVSM).set_mesh_renderer_options(
			Renderer::POSITIONAL_LIGHT_SHADOW_VSM_BIT);
	get_renderer(Type::PrepassDepth).set_mesh_renderer_options(0);
	get_renderer(Type::MotionVector).set_mesh_renderer_options(0);

	Renderer::RendererOptionFlags pcf_flags = 0;
	if (config.pcf_wide)
		pcf_flags |= Renderer::SHADOW_PCF_KERNEL_WIDE_BIT;

	auto opts = Renderer::get_mesh_renderer_options_from_lighting(*context.get_lighting_parameters());

	Util::Hasher h;
	h.u32(opts);
	h.u32(uint32_t(config.pcf_wide));
	h.u32(uint32_t(config.directional_light_vsm));
	h.u32(uint32_t(config.forward_z_prepass));
	h.u32(uint32_t(config.cascaded_directional_shadows));
	Util::Hash config_hash = h.get();

	get_renderer(Type::Deferred).set_mesh_renderer_options(pcf_flags | (opts & Renderer::POSITIONAL_DECALS_BIT));
	get_renderer(Type::ForwardOpaque).set_mesh_renderer_options(
			opts | pcf_flags | (config.forward_z_prepass ? Renderer::ALPHA_TEST_DISABLE_BIT : 0));
	opts &= ~Renderer::AMBIENT_OCCLUSION_BIT;
	get_renderer(Type::ForwardTransparent).set_mesh_renderer_options(opts | pcf_flags);

	if (config_hash != current_config_hash)
	{
		register_variants_from_cache();
		current_config_hash = config_hash;
		promote_read_write_cache_to_read_only();
	}
}

bool RendererSuite::load_variant_cache(const std::string &path)
{
	using namespace rapidjson;
	std::string json;

	if (!GRANITE_FILESYSTEM()->read_file_to_string(path, json))
		return false;

	Document doc;
	doc.Parse(json);
	if (doc.HasParseError())
	{
		LOGE("Failed to parse variant cache format!\n");
		return false;
	}

	if (!doc.HasMember("rendererSuiteCacheVersion"))
	{
		LOGE("Could not find rendererSuiteCacheVersion member.\n");
		return false;
	}

	unsigned version = doc["rendererSuiteCacheVersion"].GetUint();
	if (version != CacheVersion)
	{
		LOGW("Mismatch in renderer suite cache version, %u != %u.\n", version, CacheVersion);
		return false;
	}

	auto &maps = doc["variants"];
	for (auto itr = maps.Begin(); itr != maps.End(); ++itr)
	{
		auto &value = *itr;
		Variant variant = {};
		variant.renderer_suite_type = static_cast<RendererSuite::Type>(value["rendererSuiteType"].GetUint());
		variant.renderable_type = static_cast<RenderableType>(value["renderableType"].GetUint());
		variant.key.word = value["word"].GetUint();
		variants.push_back(variant);
	}

	LOGI("Loaded variant cache from %s.\n", path.c_str());
	return true;
}

bool RendererSuite::save_variant_cache(const std::string &path)
{
	using namespace rapidjson;
	Document doc;
	doc.SetObject();
	auto &allocator = doc.GetAllocator();

	doc.AddMember("rendererSuiteCacheVersion", uint32_t(CacheVersion), allocator);

	Value variants_array(kArrayType);

	for (int suite_type = 0; suite_type < Util::ecast(RendererSuite::Type::Count); suite_type++)
	{
		for (int renderable_type = 0; renderable_type < Util::ecast(RenderableType::Count); renderable_type++)
		{
			auto &suite = handles[suite_type]->get_shader_suites()[renderable_type];
			auto &signatures = suite.get_variant_signatures().get_thread_unsafe();
			for (auto &key : signatures)
			{
				Value variant(kObjectType);
				variant.AddMember("rendererSuiteType", suite_type, allocator);
				variant.AddMember("renderableType", renderable_type, allocator);
				variant.AddMember("word", key.key.word, allocator);
				variants_array.PushBack(variant, allocator);
			}
		}
	}

	doc.AddMember("variants", variants_array, allocator);

	StringBuffer buffer;
	Writer<StringBuffer> writer(buffer);
	doc.Accept(writer);

	auto file = GRANITE_FILESYSTEM()->open_transactional_mapping(path, buffer.GetSize());
	if (!file)
	{
		LOGE("Failed to open %s for writing.\n", path.c_str());
		return false;
	}

	memcpy(file->mutable_data(), buffer.GetString(), buffer.GetSize());

	LOGI("Saved variant cache to %s.\n", path.c_str());
	return true;
}

void RendererSuite::register_variants_from_cache()
{
	if (variants.empty())
		return;

	GRANITE_SCOPED_TIMELINE_EVENT("renderer-suite-warm-variants");

	for (auto &variant : variants)
	{
		auto *suites = handles[Util::ecast(variant.renderer_suite_type)]->get_shader_suites();
		auto &suite = suites[Util::ecast(variant.renderable_type)];
		suite.get_program(variant.key);
	}

	LOGI("Warmed cached variants.\n");
}

Renderer::Renderer(RendererType type_, const ShaderSuiteResolver *resolver_)
	: type(type_), resolver(resolver_)
{
	EVENT_MANAGER_REGISTER_LATCH(Renderer, on_pipeline_created, on_pipeline_destroyed, DevicePipelineReadyEvent);

	if (type == RendererType::GeneralDeferred || type == RendererType::GeneralForward)
		set_mesh_renderer_options(SHADOW_CASCADE_ENABLE_BIT | SHADOW_ENABLE_BIT | FOG_ENABLE_BIT);
	else
		set_mesh_renderer_options(0);
}

ShaderSuite *Renderer::get_shader_suites()
{
	return suite;
}

static const char *renderer_to_define(RendererType type)
{
	switch (type)
	{
	case RendererType::GeneralForward:
		return "RENDERER_FORWARD";

	case RendererType::GeneralDeferred:
		return "RENDERER_DEFERRED";

	case RendererType::DepthOnly:
		return "RENDERER_DEPTH";

	case RendererType::MotionVector:
		return "RENDERER_MOTION_VECTOR";

	default:
		break;
	}

	return "";
}

void Renderer::set_mesh_renderer_options_internal(RendererOptionFlags flags)
{
	auto global_defines = build_defines_from_renderer_options(type, flags);

	auto &meshlet = suite[ecast(RenderableType::Meshlet)];
	meshlet.get_base_defines() = global_defines;
	meshlet.bake_base_defines();
	auto &meshes = suite[ecast(RenderableType::LegacyMesh)];
	meshes.get_base_defines() = global_defines;
	meshes.bake_base_defines();
	auto &probes = suite[ecast(RenderableType::DebugProbe)];
	probes.get_base_defines() = global_defines;
	probes.bake_base_defines();
	auto &ground = suite[ecast(RenderableType::Ground)];
	ground.get_base_defines() = global_defines;
	ground.bake_base_defines();
	auto &ocean = suite[ecast(RenderableType::Ocean)];
	ocean.get_base_defines() = global_defines;
	ocean.bake_base_defines();

	// Skybox renderers only depend on VOLUMETRIC_FOG.
	ShaderSuite *suites[] = {
		&suite[ecast(RenderableType::Skybox)],
		&suite[ecast(RenderableType::SkyCylinder)],
	};

	for (auto *shader_suite : suites)
	{
		shader_suite->get_base_defines().clear();
		if (flags & VOLUMETRIC_FOG_ENABLE_BIT)
			shader_suite->get_base_defines().emplace_back("VOLUMETRIC_FOG", 1);
		shader_suite->get_base_defines().emplace_back(renderer_to_define(type), 1);
		shader_suite->bake_base_defines();
	}

	renderer_options = flags;
}

Renderer::RendererOptionFlags Renderer::get_mesh_renderer_options() const
{
	return renderer_options;
}

void Renderer::set_mesh_renderer_options(RendererOptionFlags flags)
{
	if (renderer_options != flags)
		set_mesh_renderer_options_internal(flags);
}

std::vector<std::pair<std::string, int>> Renderer::build_defines_from_renderer_options(
	RendererType type, RendererOptionFlags flags)
{
	std::vector<std::pair<std::string, int>> global_defines;
	if (flags & SHADOW_ENABLE_BIT)
		global_defines.emplace_back("SHADOWS", 1);
	if (flags & SHADOW_CASCADE_ENABLE_BIT)
		global_defines.emplace_back("SHADOW_CASCADES", 1);
	if (flags & VOLUMETRIC_DIFFUSE_ENABLE_BIT)
		global_defines.emplace_back("VOLUMETRIC_DIFFUSE", 1);
	if (flags & FOG_ENABLE_BIT)
		global_defines.emplace_back("FOG", 1);
	if (flags & VOLUMETRIC_FOG_ENABLE_BIT)
		global_defines.emplace_back("VOLUMETRIC_FOG", 1);
	if (flags & POSITIONAL_LIGHT_ENABLE_BIT)
		global_defines.emplace_back("POSITIONAL_LIGHTS", 1);
	if (flags & POSITIONAL_LIGHT_SHADOW_ENABLE_BIT)
		global_defines.emplace_back("POSITIONAL_LIGHTS_SHADOW", 1);
	if (flags & POSITIONAL_DECALS_BIT)
		global_defines.emplace_back("CLUSTERER_DECALS", 1);

	if (flags & SHADOW_VSM_BIT)
		global_defines.emplace_back("DIRECTIONAL_SHADOW_VSM", 1);
	if (flags & POSITIONAL_LIGHT_SHADOW_VSM_BIT)
		global_defines.emplace_back("POSITIONAL_SHADOW_VSM", 1);
	if (flags & (POSITIONAL_LIGHT_SHADOW_VSM_BIT | SHADOW_VSM_BIT))
		global_defines.emplace_back("SHADOW_RESOLVE_VSM", 1);

	if (flags & SHADOW_PCF_KERNEL_WIDE_BIT)
		global_defines.emplace_back("SHADOW_MAP_PCF_KERNEL_WIDE", 1);

	if (flags & ALPHA_TEST_DISABLE_BIT)
		global_defines.emplace_back("ALPHA_TEST_DISABLE", 1);

	if (flags & AMBIENT_OCCLUSION_BIT)
		global_defines.emplace_back("AMBIENT_OCCLUSION", 1);

	global_defines.emplace_back(renderer_to_define(type), 1);

	return global_defines;
}

Renderer::RendererOptionFlags Renderer::get_mesh_renderer_options_from_lighting(const LightingParameters &lighting)
{
	uint32_t flags = 0;

	if (lighting.shadows)
	{
		flags |= SHADOW_ENABLE_BIT;
		if (!Vulkan::format_has_depth_or_stencil_aspect(lighting.shadows->get_format()))
			flags |= SHADOW_VSM_BIT;
		if (lighting.shadows->get_create_info().layers > 1)
			flags |= SHADOW_CASCADE_ENABLE_BIT;
	}

	if (lighting.volumetric_fog)
		flags |= VOLUMETRIC_FOG_ENABLE_BIT;
	else if (lighting.fog.falloff > 0.0f)
		flags |= FOG_ENABLE_BIT;

	if (lighting.cluster)
	{
		flags |= POSITIONAL_LIGHT_ENABLE_BIT;

		if (lighting.cluster->get_cluster_bindless_set())
		{
			flags |= POSITIONAL_LIGHT_SHADOW_ENABLE_BIT;
			if (lighting.cluster->get_shadow_type() == LightClusterer::ShadowType::VSM)
				flags |= POSITIONAL_LIGHT_SHADOW_VSM_BIT;
		}

		if (lighting.cluster->clusterer_has_volumetric_decals())
			flags |= POSITIONAL_DECALS_BIT;

		if (lighting.cluster->clusterer_has_volumetric_diffuse())
			flags |= VOLUMETRIC_DIFFUSE_ENABLE_BIT;
	}

	if (lighting.ambient_occlusion)
		flags |= AMBIENT_OCCLUSION_BIT;

	return flags;
}

void Renderer::set_mesh_renderer_options_from_lighting(const LightingParameters &lighting)
{
	auto flags = get_mesh_renderer_options_from_lighting(lighting);
	set_mesh_renderer_options(flags);
}

void Renderer::setup_shader_suite(Device &device_, RendererType renderer_type)
{
	ShaderSuiteResolver default_resolver;
	auto *res = resolver ? resolver : &default_resolver;
	for (int i = 0; i < ecast(RenderableType::Count); i++)
		res->init_shader_suite(device_, suite[i], renderer_type, static_cast<RenderableType>(i));
}

void Renderer::on_pipeline_created(const DevicePipelineReadyEvent &created)
{
	device = &created.get_device();

	{
		GRANITE_SCOPED_TIMELINE_EVENT("renderer-setup-suite");
		setup_shader_suite(*device, type);
	}

	set_mesh_renderer_options_internal(renderer_options);
	for (auto &s : suite)
		s.bake_base_defines();
}

void Renderer::on_pipeline_destroyed(const DevicePipelineReadyEvent &)
{
	device = nullptr;
}

void Renderer::begin(RenderQueue &queue) const
{
	queue.reset();
	queue.set_shader_suites(suite);
	queue.set_device(device);
}

static void set_cluster_parameters_bindless(Vulkan::CommandBuffer &cmd, const LightClusterer &cluster)
{
	*cmd.allocate_typed_constant_data<ClustererParametersBindless>(0, BINDING_GLOBAL_CLUSTERER_PARAMETERS, 1) = cluster.get_cluster_parameters_bindless();
	cmd.set_storage_buffer(0, BINDING_GLOBAL_CLUSTER_TRANSFORM, *cluster.get_cluster_transform_buffer());
	cmd.set_storage_buffer(0, BINDING_GLOBAL_CLUSTER_BITMASK, *cluster.get_cluster_bitmask_buffer());
	cmd.set_storage_buffer(0, BINDING_GLOBAL_CLUSTER_RANGE, *cluster.get_cluster_range_buffer());
	if (cluster.clusterer_has_volumetric_decals())
	{
		cmd.set_storage_buffer(0, BINDING_GLOBAL_CLUSTER_BITMASK_DECAL, *cluster.get_cluster_bitmask_decal_buffer());
		cmd.set_storage_buffer(0, BINDING_GLOBAL_CLUSTER_RANGE_DECAL, *cluster.get_cluster_range_decal_buffer());
	}

	if (cluster.get_cluster_bindless_set())
	{
		cmd.set_bindless(1, cluster.get_cluster_bindless_set());

		if (cluster.clusterer_has_volumetric_diffuse())
		{
			size_t size = cluster.get_cluster_volumetric_diffuse_size();
			void *parameters = cmd.allocate_constant_data(0, BINDING_GLOBAL_VOLUMETRIC_DIFFUSE_PARAMETERS, size);
			memcpy(parameters, &cluster.get_cluster_volumetric_diffuse_data(), size);
		}

		if (cluster.clusterer_has_volumetric_fog())
		{
			size_t size = cluster.get_cluster_volumetric_fog_size();
			void *parameters = cmd.allocate_constant_data(0, BINDING_GLOBAL_VOLUMETRIC_FOG_PARAMETERS, size);
			memcpy(parameters, &cluster.get_cluster_volumetric_fog_data(), size);
		}
	}
}

void Renderer::bind_scene_transform_parameters(Vulkan::CommandBuffer &cmd, const RenderContext &context)
{
	auto *transforms = context.get_scene_transform_parameters();
	if (!transforms)
		return;

	auto transform_index = context.get_scene_transform_parameter_index();

	if (auto *buf = transforms->get_transforms())
		cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_NODE_TRANSFORMS, *buf);
	if (auto *buf = transforms->get_prev_transforms())
		cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_NODE_PREV_TRANSFORMS, *buf);
	if (auto *buf = transforms->get_aabbs())
		cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_NODE_AABBS, *buf);
	if (auto *buf = transforms->get_scene_task_buffer())
		cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_TASK_BUFFER, *buf);

	auto &manager = cmd.get_device().get_resource_manager();

	if (manager.get_mesh_encoding() == ResourceManager::MeshEncoding::MeshletEncoded)
	{
		if (auto *buf = manager.get_meshlet_header_buffer())
			cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_MESHLET_HEADER_BUFFER, *buf);
		if (auto *buf = manager.get_meshlet_stream_header_buffer())
			cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_MESHLET_STREAM_HEADER_BUFFER, *buf);
		if (auto *buf = manager.get_meshlet_payload_buffer())
			cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_MESHLET_PAYLOAD_BUFFER, *buf);
	}

	if (auto *buf = manager.get_cluster_bounds_buffer())
		cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_MESHLET_CLUSTER_BOUNDS, *buf);
	if (auto *view = context.get_scene_hiz_view())
		cmd.set_texture(0, BINDING_GLOBAL_SCENE_MESHLET_HIZ, *view);

	if (transform_index != UINT32_MAX)
		if (auto *buf = transforms->get_occlusion_state(transform_index))
			cmd.set_storage_buffer(0, BINDING_GLOBAL_SCENE_OCCLUSION_STATE, *buf);
}

void Renderer::bind_meshlet_culling_ubo(
	Vulkan::CommandBuffer &cmd, unsigned desc_set, unsigned binding, const RenderContext &context,
	const VkViewport &viewport, bool cw)
{
	auto *ubo = cmd.allocate_typed_constant_data<MeshletViewportUBO>(desc_set, binding, 1);
	ubo->viewport = vec4(viewport.x + 0.5f * viewport.width - 0.5f,
					viewport.y + 0.5f * viewport.height - 0.5f,
					0.5f * viewport.width, 0.5f * viewport.height);
	ubo->winding = cw ? -1.0f : 1.0f;

	memcpy(ubo->planes, context.get_visibility_frustum().get_planes(), sizeof(ubo->planes));
	ubo->view = context.get_render_parameters().view;

	vec2 viewport_half = 0.5f * vec2(viewport.width, viewport.height);
	vec4 viewport_scale_bias = viewport_half.xyxy();

	viewport_scale_bias.z +=
			viewport_scale_bias.x * context.get_render_parameters().projection[3].x;
	viewport_scale_bias.w +=
			viewport_scale_bias.y * context.get_render_parameters().projection[3].y;

	viewport_scale_bias.x *= context.get_render_parameters().projection[0].x;
	viewport_scale_bias.y *= -context.get_render_parameters().projection[1].y;
	ubo->viewport_scale_bias = viewport_scale_bias;

	if (const auto *hiz = context.get_scene_hiz_view())
	{
		ubo->hiz_resolution.x = hiz->get_view_width() << context.get_scene_hiz_min_lod();
		ubo->hiz_resolution.y = hiz->get_view_height() << context.get_scene_hiz_min_lod();
		ubo->hiz_min_lod = context.get_scene_hiz_min_lod();
		ubo->hiz_max_lod = (hiz->get_create_info().levels - 1) + context.get_scene_hiz_min_lod();
	}
}

void Renderer::bind_lighting_parameters(Vulkan::CommandBuffer &cmd, const RenderContext &context)
{
	auto *lighting = context.get_lighting_parameters();
	if (!lighting)
		return;

	auto *combined = cmd.allocate_typed_constant_data<CombinedRenderParameters>(0, BINDING_GLOBAL_RENDER_PARAMETERS, 1);
	memset(combined, 0, sizeof(*combined));

	cmd.set_sampler(0, BINDING_GLOBAL_LINEAR_SAMPLER, StockSampler::LinearClamp);
	cmd.set_sampler(0, BINDING_GLOBAL_SHADOW_SAMPLER, StockSampler::LinearShadow);

	if (lighting->volumetric_fog)
	{
		cmd.set_texture(0, BINDING_GLOBAL_VOLUMETRIC_FOG, lighting->volumetric_fog->get_view(), StockSampler::LinearClamp);
		combined->volumetric_fog.slice_z_log2_scale = lighting->volumetric_fog->get_slice_z_log2_scale();
	}
	else
		combined->fog = lighting->fog;

	combined->shadow = lighting->shadow;
	combined->directional = lighting->directional;

	combined->resolution.resolution = vec2(cmd.get_viewport().width, cmd.get_viewport().height);
	combined->resolution.inv_resolution = vec2(1.0f / cmd.get_viewport().width, 1.0f / cmd.get_viewport().height);

	auto *brdf = cmd.get_device().get_resource_manager().get_image_view_blocking(GRANITE_COMMON_RENDERER_DATA()->brdf_tables);
	VK_ASSERT(brdf);
	cmd.set_texture(0, BINDING_GLOBAL_BRDF_TABLE, *brdf, Vulkan::StockSampler::LinearClamp);

	if (lighting->shadows != nullptr)
	{
		auto sampler = format_has_depth_or_stencil_aspect(lighting->shadows->get_format()) ? StockSampler::LinearShadow
		                                                                                   : StockSampler::LinearClamp;
		cmd.set_texture(0, BINDING_GLOBAL_DIRECTIONAL_SHADOW, *lighting->shadows, sampler);
	}

	if (lighting->ambient_occlusion)
		cmd.set_texture(0, BINDING_GLOBAL_AMBIENT_OCCLUSION, *lighting->ambient_occlusion, StockSampler::LinearClamp);

	if (lighting->cluster && lighting->cluster->get_cluster_bitmask_buffer())
		set_cluster_parameters_bindless(cmd, *lighting->cluster);

	if (lighting->volumetric_diffuse)
	{
		cmd.set_buffer_view(0, BINDING_GLOBAL_VOLUMETRIC_DIFFUSE_FALLBACK_VOLUME,
							lighting->volumetric_diffuse->get_fallback_volume_view());
	}
}

void Renderer::bind_global_parameters(Vulkan::CommandBuffer &cmd, const RenderContext &context)
{
	auto *global = cmd.allocate_typed_constant_data<RenderParameters>(0, BINDING_GLOBAL_TRANSFORM, 1);
	*global = context.get_render_parameters();

	cmd.set_sampler(0, BINDING_GLOBAL_GEOMETRY_SAMPLER_WRAP, StockSampler::DefaultGeometryFilterWrap);
	cmd.set_sampler(0, BINDING_GLOBAL_GEOMETRY_SAMPLER_CLAMP, StockSampler::DefaultGeometryFilterClamp);
}

void Renderer::set_render_context_parameter_binder(RenderContextParameterBinder *binder)
{
	render_context_parameter_binder = binder;
}

void Renderer::promote_read_write_cache_to_read_only()
{
	for (auto &s : suite)
		s.promote_read_write_cache_to_read_only();
}

void Renderer::render_mesh_assets(Vulkan::CommandBuffer &cmd, const RenderContext &context,
                                  DrawPipeline pipe, const FlushParameters *params,
                                  RendererFlushFlags options, bool skinned) const
{
	auto &manager = device->get_resource_manager();
	auto encoding = manager.get_mesh_encoding();

	if (pipe == DrawPipeline::AlphaTest && (options & MESH_ASSET_IGNORE_ALPHA_TEST_BIT) != 0)
		pipe = DrawPipeline::Opaque;

	auto *transforms = context.get_scene_transform_parameters();
	if (!transforms)
		return;

	auto *task_range_buffer = transforms->get_task_buffer();
	if (!task_range_buffer)
		return;

	auto range = (options & MESH_ASSET_MOTION_VECTOR_BIT) != 0
		             ? transforms->get_task_range_motion_vector(skinned)
		             : transforms->get_task_range(pipe, skinned);
	if (range.second == 0)
		return;

	GRANITE_MATERIAL_MANAGER()->set_bindless(cmd, 2);
	GRANITE_MATERIAL_MANAGER()->set_material_payloads(cmd, 3, 1);

	if (encoding == ResourceManager::MeshEncoding::Classic || encoding == ResourceManager::MeshEncoding::VBOAndIBOMDI)
	{
		auto *ibo = manager.get_index_buffer();
		auto *pos = manager.get_position_buffer();
		auto *attr = manager.get_attribute_buffer();

		VkIndexType index_type;
		if (encoding == ResourceManager::MeshEncoding::Classic)
			index_type = VK_INDEX_TYPE_UINT32;
		else if (device->get_device_features().vk14_features.indexTypeUint8)
			index_type = VK_INDEX_TYPE_UINT8;
		else
			index_type = VK_INDEX_TYPE_UINT16;

		cmd.set_index_buffer(*ibo, 0, index_type);

		cmd.set_vertex_binding(0, *pos, 0, 12);
		cmd.set_vertex_binding(1, *attr, 0, 16);
		cmd.set_vertex_attrib(0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0);
		cmd.set_vertex_attrib(1, 1, VK_FORMAT_A2B10G10R10_SNORM_PACK32, 0);
		cmd.set_vertex_attrib(2, 1, VK_FORMAT_A2B10G10R10_SNORM_PACK32, 4);
		cmd.set_vertex_attrib(3, 1, VK_FORMAT_R32G32_SFLOAT, 8);

		if (skinned)
		{
			auto *skin = manager.get_skinning_buffer();
			cmd.set_vertex_binding(2, *skin, 0, 8);
			cmd.set_vertex_attrib(4, 2, VK_FORMAT_R8G8B8A8_UINT, 0);
			cmd.set_vertex_attrib(5, 2, VK_FORMAT_R8G8B8A8_UNORM, 4);
		}
	}

	uint32_t attribute_mask = 0;
	uint32_t texture_mask = 0;

	// Ubershader approach, assume everything can happen.
	// We split skinned vs non-skinned since the complexity level is quite different.
	attribute_mask |= MESH_ATTRIBUTE_POSITION_BIT | MESH_ATTRIBUTE_UV_BIT | MESH_ATTRIBUTE_NORMAL_BIT |
					  MESH_ATTRIBUTE_TANGENT_BIT;
	if (skinned)
		attribute_mask |= MESH_ATTRIBUTE_BONE_INDEX_BIT | MESH_ATTRIBUTE_BONE_WEIGHTS_BIT;

	texture_mask |= MATERIAL_TEXTURE_BASE_COLOR_BIT | MATERIAL_TEXTURE_METALLIC_ROUGHNESS_BIT |
					MATERIAL_TEXTURE_NORMAL_BIT | MATERIAL_TEXTURE_OCCLUSION_BIT | MATERIAL_TEXTURE_EMISSIVE_BIT;

	switch (encoding)
	{
		// TODO: Figure how we're going to do manual culling.
	case ResourceManager::MeshEncoding::Classic:
		break;

	case ResourceManager::MeshEncoding::VBOAndIBOMDI:
	{
		auto key = VariantSignatureKey::build(pipe, attribute_mask, texture_mask);
		auto *prog = suite[ecast(RenderableType::Meshlet)].get_program(key);
		cmd.set_program(prog);

		MDICall mdi;

		uint32_t transform_index = context.get_scene_transform_parameter_index();
		if (transform_index != RenderContext::InvalidSceneTransformIndex)
		{
			// For persistently registered render contexts, MDI space is allocated persistently.
			SceneTransformManager::CullingPhase phase;
			if (options & MESH_ASSET_MOTION_VECTOR_BIT)
				phase = SceneTransformManager::CullingPhase::MotionVector;
			else if (options & MESH_ASSET_PHASE_2_BIT)
				phase = SceneTransformManager::CullingPhase::Second;
			else
				phase = SceneTransformManager::CullingPhase::First;

			mdi = transforms->get_mdi_call_parameters(transform_index, phase, pipe, skinned);
		}
		else if (params)
			mdi = params->get_mdi_call(pipe, skinned);
		else
			mdi = {};

		if (mdi.indirect_buffer && mdi.indirect_count_max)
		{
			cmd.draw_indexed_multi_indirect(*mdi.indirect_buffer, mdi.indirect_offset,
											mdi.indirect_count_max,
											sizeof(VkDrawIndexedIndirectCommand),
											*mdi.indirect_buffer, mdi.indirect_count_offset);
		}

		break;
	}

	case ResourceManager::MeshEncoding::MeshletDecoded:
	case ResourceManager::MeshEncoding::MeshletEncoded:
	{
		uint32_t variant_id = 0;
		if (manager.mesh_rendering_is_hierarchical_task())
			variant_id |= 1u << 0;
		if (manager.mesh_rendering_is_local_invocation_indexed())
			variant_id |= 1u << 1;
		if (manager.mesh_rendering_is_wave_culled() ||
		    cmd.get_device().get_device_features().driver_id == VK_DRIVER_ID_AMD_PROPRIETARY ||
		    cmd.get_device().get_device_features().driver_id == VK_DRIVER_ID_AMD_OPEN_SOURCE)
		{
			// AMD prop drivers don't expose task/mesh control even though it will work just fine as-is.
			variant_id |= 1u << 2;
		}

		if ((options & MESH_ASSET_PHASE_1_BIT) != 0)
			variant_id |= 1u << 3;
		if ((options & MESH_ASSET_PHASE_2_BIT) != 0)
			variant_id |= 1u << 4;
		if ((options & MESH_ASSET_FORCE_ALL_VISIBLE_BIT) != 0)
			variant_id |= 1u << 5;

		auto key = VariantSignatureKey::build(pipe, attribute_mask, texture_mask, variant_id);
		auto *prog = suite[ecast(RenderableType::Meshlet)].get_program(key);
		cmd.set_program(prog);

		if (encoding == ResourceManager::MeshEncoding::MeshletDecoded)
		{
			auto *indirect = manager.get_indirect_buffer();
			auto *ibo = manager.get_index_buffer();
			auto *pos = manager.get_position_buffer();
			auto *attr = manager.get_attribute_buffer();
			cmd.set_storage_buffer(3, 2, *indirect);
			cmd.set_storage_buffer(3, 3, *ibo);
			cmd.set_storage_buffer(3, 4, *pos);
			cmd.set_storage_buffer(3, 5, *attr);

			if (skinned)
			{
				auto *skinning = manager.get_skinning_buffer();
				cmd.set_storage_buffer(3, 6, *skinning);
			}
		}

		bind_meshlet_culling_ubo(cmd, 3, 0, context, cmd.get_viewport(),
		                         (options & FRONT_FACE_CLOCKWISE_BIT) != 0);

		struct
		{
			uint32_t offset;
			uint32_t count;
		} push = {};

		cmd.enable_subgroup_size_control(true, VK_SHADER_STAGE_MESH_BIT_EXT);
		cmd.enable_subgroup_size_control(true, VK_SHADER_STAGE_TASK_BIT_EXT);

		if (manager.mesh_rendering_is_wave_culled())
			cmd.set_subgroup_size_log2(true, 5, 5, VK_SHADER_STAGE_MESH_BIT_EXT);
		if (device->supports_subgroup_size_log2(true, 5, 5, VK_SHADER_STAGE_TASK_BIT_EXT))
			cmd.set_subgroup_size_log2(true, 5, 5, VK_SHADER_STAGE_TASK_BIT_EXT);

		cmd.set_specialization_constant_mask(3);
		const bool is_ortho = context.get_render_parameters().projection[3].w == 1.0f;
		cmd.set_specialization_constant(0, is_ortho);
		cmd.set_specialization_constant(1, skinned);

		uint32_t hierarchy_scale_log2 = device->get_resource_manager().mesh_rendering_is_hierarchical_task() ? 7 : 0;
		uint32_t hierarchy_scale = 1u << hierarchy_scale_log2;

		auto max_tasks_per_dispatch = device->get_device_features().mesh_shader_properties.maxTaskWorkGroupCount[0] * hierarchy_scale;
		for (size_t i = 0; i < range.second; i += max_tasks_per_dispatch)
		{
			auto to_draw = std::min<size_t>(range.second - i, max_tasks_per_dispatch);
			push.offset = range.first + uint32_t(i);
			push.count = to_draw;
			cmd.push_constants(&push, 0, sizeof(push));
			cmd.draw_mesh_tasks((to_draw + hierarchy_scale - 1) >> hierarchy_scale_log2, 1, 1);
		}

		cmd.enable_subgroup_size_control(false, VK_SHADER_STAGE_MESH_BIT_EXT);
		cmd.enable_subgroup_size_control(false, VK_SHADER_STAGE_TASK_BIT_EXT);
		break;
	}

	default:
		break;
	}
}

void Renderer::flush_subset(Vulkan::CommandBuffer &cmd, const RenderQueue &queue, const RenderContext &context,
                            RendererFlushFlags options, const FlushParameters *parameters, unsigned index, unsigned num_indices) const
{
	assert((options & SKIP_SORTING_BIT) != 0);

	if (render_context_parameter_binder)
	{
		render_context_parameter_binder->bind_render_context_parameters(cmd, context, parameters);
	}
	else
	{
		bind_global_parameters(cmd, context);
		bind_lighting_parameters(cmd, context);
		bind_scene_transform_parameters(cmd, context);
	}

	cmd.set_opaque_state();

	if (options & FRONT_FACE_CLOCKWISE_BIT)
		cmd.set_front_face(VK_FRONT_FACE_CLOCKWISE);

	if (options & NO_COLOR_BIT)
		cmd.set_color_write_mask(0);

	if (options & DEPTH_STENCIL_READ_ONLY_BIT)
		cmd.set_depth_test(true, false);

	if (options & DEPTH_BIAS_BIT)
	{
		cmd.set_depth_bias(true);
		if (options & DEPTH_BIAS_MINIMAL_BIT)
			cmd.set_depth_bias(-1.0f, -1.0f);
		else
			cmd.set_depth_bias(-4.0f, -3.0f);
	}

	if (options & DEPTH_TEST_EQUAL_BIT)
		cmd.set_depth_compare(VK_COMPARE_OP_EQUAL);

	CommandBufferSavedState state = {};
	cmd.save_state(COMMAND_BUFFER_SAVED_SCISSOR_BIT | COMMAND_BUFFER_SAVED_VIEWPORT_BIT | COMMAND_BUFFER_SAVED_RENDER_STATE_BIT, state);

	if ((options & (MESH_ASSET_OPAQUE_BIT | MESH_ASSET_MOTION_VECTOR_BIT)) != 0)
	{
		render_mesh_assets(cmd, context, DrawPipeline::Opaque, parameters, options, false);
		render_mesh_assets(cmd, context, DrawPipeline::Opaque, parameters, options, true);
	}

	if ((options & MESH_ASSET_OPAQUE_BIT) != 0 && (options & MESH_ASSET_MOTION_VECTOR_BIT) == 0)
	{
		render_mesh_assets(cmd, context, DrawPipeline::AlphaTest, parameters, options, false);
		render_mesh_assets(cmd, context, DrawPipeline::AlphaTest, parameters, options, true);
	}

	queue.dispatch_subset(Queue::Opaque, cmd, &state, index, num_indices);

	if (type == RendererType::GeneralForward)
	{
		// Forward renderers can also render transparent objects.
		cmd.restore_state(state);
		cmd.set_blend_enable(true);
		cmd.set_blend_factors(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
		cmd.set_blend_op(VK_BLEND_OP_ADD);
		cmd.set_depth_test(true, false);
		cmd.save_state(COMMAND_BUFFER_SAVED_SCISSOR_BIT | COMMAND_BUFFER_SAVED_VIEWPORT_BIT | COMMAND_BUFFER_SAVED_RENDER_STATE_BIT, state);

		if ((options & MESH_ASSET_TRANSPARENT_BIT) != 0)
		{
			render_mesh_assets(cmd, context, DrawPipeline::AlphaBlend, parameters, options, false);
			render_mesh_assets(cmd, context, DrawPipeline::AlphaBlend, parameters, options, true);
		}

		queue.dispatch_subset(Queue::Transparent, cmd, &state, index, num_indices);
	}
}

void Renderer::flush(Vulkan::CommandBuffer &cmd, RenderQueue &queue,
                     const RenderContext &context, RendererFlushFlags options,
                     const FlushParameters *params) const
{
	if ((options & SKIP_SORTING_BIT) == 0)
		queue.sort();
	flush_subset(cmd, queue, context, options | SKIP_SORTING_BIT, params, 0, 1);
}

void Renderer::flush(Vulkan::CommandBuffer &cmd, const RenderQueue &queue,
                     const RenderContext &context, RendererFlushFlags options,
                     const FlushParameters *params) const
{
	if ((options & SKIP_SORTING_BIT) == 0)
		LOGE("SKIP_SORTING was not specified!\n");
	flush_subset(cmd, queue, context, options | SKIP_SORTING_BIT, params, 0, 1);
}

DebugMeshInstanceInfo &Renderer::render_debug(RenderQueue &queue, const RenderContext &context, unsigned count)
{
	DebugMeshInfo debug;

	auto *instance_data = queue.allocate_one<DebugMeshInstanceInfo>();
	instance_data->count = count;
	instance_data->colors = queue.allocate_many<vec4>(count);
	instance_data->positions = queue.allocate_many<vec3>(count);

	Hasher hasher;
	hasher.string("debug");
	auto instance_key = hasher.get();
	auto sorting_key = RenderInfo::get_sort_key(context, Queue::Opaque, hasher.get(), hasher.get(), vec3(0.0f));
	debug.MVP = context.get_render_parameters().view_projection;

	auto *debug_info = queue.push<DebugMeshInfo>(Queue::Opaque, instance_key, sorting_key,
	                                             RenderFunctions::debug_mesh_render,
	                                             instance_data);

	if (debug_info)
	{
		debug.program = suite[ecast(RenderableType::DebugMesh)].get_program(
			VariantSignatureKey::build(DrawPipeline::Opaque,
			                           MESH_ATTRIBUTE_POSITION_BIT |
			                           MESH_ATTRIBUTE_VERTEX_COLOR_BIT, 0));
		*debug_info = debug;
	}

	return *instance_data;
}

template <typename T>
inline void dump_debug_coords(vec3 *pos, const T &t)
{
	*pos++ = t.get_coord(0.0f, 0.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 0.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 0.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 0.0f, 1.0f);
	*pos++ = t.get_coord(1.0f, 0.0f, 1.0f);
	*pos++ = t.get_coord(0.0f, 0.0f, 1.0f);
	*pos++ = t.get_coord(0.0f, 0.0f, 1.0f);
	*pos++ = t.get_coord(0.0f, 0.0f, 0.0f);

	*pos++ = t.get_coord(0.0f, 1.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 1.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 1.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 1.0f, 1.0f);
	*pos++ = t.get_coord(1.0f, 1.0f, 1.0f);
	*pos++ = t.get_coord(0.0f, 1.0f, 1.0f);
	*pos++ = t.get_coord(0.0f, 1.0f, 1.0f);
	*pos++ = t.get_coord(0.0f, 1.0f, 0.0f);

	*pos++ = t.get_coord(0.0f, 0.0f, 0.0f);
	*pos++ = t.get_coord(0.0f, 1.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 0.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 1.0f, 0.0f);
	*pos++ = t.get_coord(1.0f, 0.0f, 1.0f);
	*pos++ = t.get_coord(1.0f, 1.0f, 1.0f);
	*pos++ = t.get_coord(0.0f, 0.0f, 1.0f);
	*pos++ = t.get_coord(0.0f, 1.0f, 1.0f);
}

void Renderer::render_debug_frustum(RenderQueue &queue, const RenderContext &context, const Frustum &frustum, const vec4 &color)
{
	auto &debug = render_debug(queue, context, 12 * 2);
	for (unsigned i = 0; i < debug.count; i++)
		debug.colors[i] = color;
	dump_debug_coords(debug.positions, frustum);
}

void Renderer::render_debug_aabb(RenderQueue &queue, const RenderContext &context, const AABB &aabb, const vec4 &color)
{
	auto &debug = render_debug(queue, context, 12 * 2);
	for (unsigned i = 0; i < debug.count; i++)
		debug.colors[i] = color;
	dump_debug_coords(debug.positions, aabb);
}

static std::atomic<uint32_t> seed;

void SoftRTLightingRenderer::filter_soft_shadows_rt(
		Vulkan::CommandBuffer &cmd, const RenderContext &context,
		const FilterResources &resources)
{
	cmd.set_program("builtin://shaders/post/ffx-shadow-denoiser/filter_soft_shadows_pass0.spv");

	cmd.set_texture(0, 0, *resources.depth);
	cmd.set_texture(0, 1, *resources.normal);
	cmd.set_storage_buffer(0, 2, *resources.tile_metadata);

	// The output of the first denoiser pass is supposed to be fed back to tile classification pass.
	// However, it seems to work a bit better for me to not do that.
	cmd.set_texture(0, 3, *resources.scratch0);
	cmd.set_storage_texture(0, 4, *resources.scratch1);

	struct UBO
	{
		mat4 projection_inverse;
		uvec2 buffer_dimensions;
		vec2 inv_buffer_dimensions;
		float depth_similarity_sigma;
		float padding[3];
	};

	auto *ubo = cmd.allocate_typed_constant_data<UBO>(1, 0, 1);
	ubo->projection_inverse = context.get_render_parameters().inv_projection;
	ubo->buffer_dimensions.x = float(resources.output->get_view_width());
	ubo->buffer_dimensions.y = float(resources.output->get_view_height());
	ubo->inv_buffer_dimensions.x = 1.0f / float(resources.output->get_view_width());
	ubo->inv_buffer_dimensions.y = 1.0f / float(resources.output->get_view_height());
	ubo->depth_similarity_sigma = 1.0f;

	cmd.dispatch((resources.output->get_view_width() + 7) / 8, (resources.output->get_view_height() + 7) / 8, 1);

	cmd.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
	            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

	// Pass 1
	{
		cmd.set_program("builtin://shaders/post/ffx-shadow-denoiser/filter_soft_shadows_pass1.spv");
		cmd.set_texture(0, 3, *resources.scratch1);
		cmd.set_storage_texture(0, 4, *resources.scratch2);
		cmd.dispatch((resources.output->get_view_width() + 7) / 8, (resources.output->get_view_height() + 7) / 8, 1);
	}

	cmd.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

	// Pass 2
	{
		cmd.set_program("builtin://shaders/post/ffx-shadow-denoiser/filter_soft_shadows_pass2.spv");
		cmd.set_texture(0, 3, *resources.scratch2);
		cmd.set_storage_texture(0, 4, *resources.output);
		cmd.dispatch((resources.output->get_view_width() + 7) / 8, (resources.output->get_view_height() + 7) / 8, 1);
	}
}

void SoftRTLightingRenderer::tile_classification_directional_shadows_rt(
		Vulkan::CommandBuffer &cmd, const RenderContext &context,
		const TileClassificationResources &resources)
{
	// For now, just use the raw HLSL output as-is. Can port to GLSL if need be.
	cmd.set_program("builtin://shaders/post/ffx-shadow-denoiser/tile_classification.spv");
	cmd.set_texture(0, 0, *resources.depth);
	cmd.set_texture(0, 1, *resources.mv);
	cmd.set_texture(0, 2, *resources.normal);
	cmd.set_texture(0, 3, resources.history ? *resources.history : *resources.normal);
	cmd.set_texture(0, 4, resources.depth_history ? *resources.depth_history : *resources.depth);
	cmd.set_storage_buffer(0, 5, *resources.raw_trace_buffer);
	cmd.set_storage_buffer(0, 6, *resources.tile_metadata);
	cmd.set_storage_texture(0, 7, *resources.reprojection_results);
	cmd.set_texture(0, 8, resources.moments_history ? *resources.moments_history : *resources.depth);
	cmd.set_storage_texture(0, 9, *resources.moments);
	cmd.set_sampler(0, 10, StockSampler::LinearClamp);

	struct UBO
	{
		vec3 eye;
		int32_t first_frame;
		uvec2 buffer_dimensions;
		vec2 inv_buffer_dimensions;
		mat4 projection_inverse;
		mat4 reprojection_matrix;
		mat4 view_projection_inverse;
	};

	auto *ubo = cmd.allocate_typed_constant_data<UBO>(1, 0, 1);
	ubo->eye = context.get_render_parameters().camera_position;
	ubo->first_frame = resources.depth_history == nullptr;
	ubo->buffer_dimensions.x = resources.depth->get_view_width();
	ubo->buffer_dimensions.y = resources.depth->get_view_height();
	ubo->inv_buffer_dimensions.x = 1.0f / float(resources.depth->get_view_width());
	ubo->inv_buffer_dimensions.y = 1.0f / float(resources.depth->get_view_height());
	ubo->projection_inverse = context.get_render_parameters().inv_projection;

	// I guess we need to keep the jitter so that reprojection analysis can work?
	ubo->reprojection_matrix = context.get_render_parameters().prev_view_projection *
	                           context.get_render_parameters().inv_view_projection;

	ubo->view_projection_inverse = context.get_render_parameters().inv_view_projection;

	cmd.enable_subgroup_size_control(false);

	if (cmd.get_device().supports_subgroup_size_log2(true, 5, 5))
	{
		cmd.enable_subgroup_size_control(true);
		cmd.set_subgroup_size_log2(true, 5, 5);
	}
	else if (cmd.get_device().supports_subgroup_size_log2(true, 2, 6))
	{
		cmd.enable_subgroup_size_control(true);
		cmd.set_subgroup_size_log2(true, 2, 6);
	}

	cmd.dispatch((resources.depth->get_view_width() + 7) / 8, (resources.depth->get_view_height() + 7) / 8, 1);
	cmd.enable_subgroup_size_control(false);
}

void SoftRTLightingRenderer::render_ambient_occlusion_rt(Vulkan::CommandBuffer &cmd, const RenderContext &context,
                                                        const Vulkan::Buffer &output, const Vulkan::ImageView &depth,
                                                        const Vulkan::ImageView &normal, uint32_t ao_seed)
{
	const auto *tlas = context.get_scene_transform_parameters()->get_tlas();
	auto *indirect = cmd.get_device().get_resource_manager().get_indirect_buffer();
	auto *index = cmd.get_device().get_resource_manager().get_index_buffer();
	auto *attribute = cmd.get_device().get_resource_manager().get_attribute_buffer();

	if (!tlas || !indirect || !index || !attribute)
	{
		cmd.barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
					VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
		cmd.fill_buffer(output, 0);
		cmd.barrier(VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
					VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
		return;
	}

	cmd.set_program("builtin://shaders/lights/rt_ambient.comp");

	// Testing only for now. Use basic RT shadows instead of the shadow maps.
	GRANITE_MATERIAL_MANAGER()->set_bindless(cmd, 1);
	cmd.set_rtas(0, 0, *tlas);
	cmd.set_sampler(0, 1, StockSampler::LinearWrap);
	cmd.set_sampler(0, 2, StockSampler::LinearClamp);

	struct ShadowsPush
	{
		mat4 inv_view_projection;
		alignas(8) vec2 inv_resolution;
		uint32_t seed;
		uint32_t num_tiles_x;
		float max_distance;
	} shadows_push = {};

	shadows_push.inv_view_projection = context.get_render_parameters().inv_view_projection;
	shadows_push.inv_resolution.x = 1.0f / float(depth.get_view_width());
	shadows_push.inv_resolution.y = 1.0f / float(depth.get_view_height());
	shadows_push.seed = ao_seed;
	shadows_push.num_tiles_x = (depth.get_view_width() + 7) / 8;
	shadows_push.max_distance = 2.0f;
	cmd.push_constants(&shadows_push, 0, sizeof(shadows_push));

	cmd.set_storage_buffer(0, 3, *indirect);
	cmd.set_storage_buffer(0, 4, *index);
	cmd.set_storage_buffer(0, 5, *attribute);
	cmd.set_texture(0, 6, depth);
	cmd.set_texture(0, 7, normal);
	cmd.set_storage_buffer(0, 8, output);

	auto *blue = cmd.get_device().get_resource_manager().get_image_view_blocking(GRANITE_COMMON_RENDERER_DATA()->blue_noise_table);
	cmd.set_texture(0, 9, *blue);

	cmd.enable_subgroup_size_control(true);

	// Force Wave32 if we can.
	if (cmd.get_device().supports_subgroup_size_log2(true, 2, 5))
		cmd.set_subgroup_size_log2(true, 2, 5);
	else
		cmd.set_subgroup_size_log2(true, 2, 6);

	cmd.dispatch((depth.get_view_width() + 7) / 8, (depth.get_view_height() + 7) / 8, 1);
	cmd.enable_subgroup_size_control(false);
}

void SoftRTLightingRenderer::render_directional_shadows_rt(
		CommandBuffer &cmd, const RenderContext &context, const Vulkan::Buffer &output,
		const Vulkan::ImageView &depth, uint32_t shadow_seed)
{
	const auto *tlas = context.get_scene_transform_parameters()->get_tlas();
	auto *indirect = cmd.get_device().get_resource_manager().get_indirect_buffer();
	auto *index = cmd.get_device().get_resource_manager().get_index_buffer();
	auto *attribute = cmd.get_device().get_resource_manager().get_attribute_buffer();

	if (!tlas || !indirect || !index || !attribute)
	{
		cmd.barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
					VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
		cmd.fill_buffer(output, 0);
		cmd.barrier(VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
		            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
		return;
	}

	cmd.set_program("builtin://shaders/lights/rt_directional.comp");

	// Testing only for now. Use basic RT shadows instead of the shadow maps.
	GRANITE_MATERIAL_MANAGER()->set_bindless(cmd, 1);
	cmd.set_rtas(0, 0, *tlas);
	cmd.set_sampler(0, 1, StockSampler::LinearWrap);
	cmd.set_sampler(0, 2, StockSampler::LinearClamp);

	struct ShadowsPush
	{
		mat4 inv_view_projection;
		alignas(16) vec3 sun_direction;
		alignas(8) vec2 inv_resolution;
		uint32_t seed;
		uint32_t num_tiles_x;
	} shadows_push = {};

	shadows_push.inv_view_projection = context.get_render_parameters().inv_view_projection;
	shadows_push.sun_direction = context.get_lighting_parameters()->directional.direction;
	shadows_push.inv_resolution.x = 1.0f / float(depth.get_view_width());
	shadows_push.inv_resolution.y = 1.0f / float(depth.get_view_height());
	shadows_push.seed = shadow_seed;
	shadows_push.num_tiles_x = (depth.get_view_width() + 7) / 8;
	cmd.push_constants(&shadows_push, 0, sizeof(shadows_push));

	cmd.set_storage_buffer(0, 3, *indirect);
	cmd.set_storage_buffer(0, 4, *index);
	cmd.set_storage_buffer(0, 5, *attribute);
	cmd.set_texture(0, 6, depth);
	cmd.set_storage_buffer(0, 7, output);

	auto *blue = cmd.get_device().get_resource_manager().get_image_view_blocking(GRANITE_COMMON_RENDERER_DATA()->blue_noise_table);
	cmd.set_texture(0, 8, *blue);

	cmd.enable_subgroup_size_control(true);

	// Force Wave32 if we can.
	if (cmd.get_device().supports_subgroup_size_log2(true, 2, 5))
		cmd.set_subgroup_size_log2(true, 2, 5);
	else
		cmd.set_subgroup_size_log2(true, 2, 6);

	cmd.dispatch((depth.get_view_width() + 7) / 8, (depth.get_view_height() + 7) / 8, 1);
	cmd.enable_subgroup_size_control(false);
}

static inline std::string tagcat(const std::string &a, const std::string &b)
{
	return a + "-" + b;
}

void SoftRTLightingRenderer::add_svgf_denoiser_passes(
		RenderGraph &graph, RenderContext &context,
		const std::string &tag,
		const std::string &output,
		const std::string &input,
		const std::string &depth,
		const std::string &normal,
		const std::string &mv)
{
	// B10R11G11 seems too problematic for denoiser.
	// It's enough for shadow denoising I guess ...
	AttachmentInfo moments_info;
	moments_info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
	moments_info.size_class = InputRelative;
	moments_info.size_relative_name = input;

	AttachmentInfo color_variance_info;
	color_variance_info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
	color_variance_info.size_class = InputRelative;
	color_variance_info.size_relative_name = input;

	AttachmentInfo filter_output_info;
	filter_output_info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
	filter_output_info.size_class = InputRelative;
	filter_output_info.size_relative_name = input;

	// Temporal pass.
	{
		auto &temporal_pass = graph.add_pass(tagcat("svgf-temporal", tag), RENDER_GRAPH_QUEUE_COMPUTE_BIT);

		auto &moments = temporal_pass.add_storage_texture_output(tagcat("svgf-moments", tag), moments_info);
		auto &moments_hist = temporal_pass.add_history_input(tagcat("svgf-moments", tag));

		auto &depth_input = temporal_pass.add_texture_input(depth);
		auto &depth_hist = temporal_pass.add_history_input(depth);

		auto &color_variance = temporal_pass.add_storage_texture_output(tagcat("svgf-color-variance", tag), color_variance_info);

		// Feed back the output of the first filter pass.
		auto &color_variance_hist = temporal_pass.add_history_input(tagcat("svgf-pass0", tag));

		auto &mv_input = temporal_pass.add_texture_input(mv);
		auto &color_input = temporal_pass.add_texture_input(input);

		SamplerCreateInfo samp_info = {};
		samp_info.address_mode_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		samp_info.address_mode_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		samp_info.address_mode_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		samp_info.border_color = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
		samp_info.mag_filter = VK_FILTER_LINEAR;
		samp_info.min_filter = VK_FILTER_LINEAR;
		auto sampler = graph.get_device().create_sampler(samp_info);

		temporal_pass.set_build_render_pass([&, sampler](CommandBuffer &cmd)
		{
			cmd.set_program("builtin://shaders/post/svgf/temporal_moments.comp");

			auto *moments_hist_view = graph.get_physical_history_texture_resource(moments_hist);
			auto &moments_view = graph.get_physical_texture_resource(moments);

			auto *color_variance_hist_view = graph.get_physical_history_texture_resource(color_variance_hist);
			auto &color_variance_view = graph.get_physical_texture_resource(color_variance);

			auto *depth_hist_view = graph.get_physical_history_texture_resource(depth_hist);
			auto &depth_view = graph.get_physical_texture_resource(depth_input);

			auto &mv_view = graph.get_physical_texture_resource(mv_input);
			auto &input_view = graph.get_physical_texture_resource(color_input);

			cmd.set_texture(0, 0, moments_hist_view ? *moments_hist_view : input_view, *sampler);
			cmd.set_storage_texture(0, 1, moments_view);
			cmd.set_texture(0, 2, color_variance_hist_view ? *color_variance_hist_view : input_view, *sampler);
			cmd.set_texture(0, 3, input_view);
			cmd.set_storage_texture(0, 4, color_variance_view);
			cmd.set_texture(0, 5, depth_view, *sampler);
			cmd.set_texture(0, 6, depth_hist_view ? *depth_hist_view : depth_view, *sampler);
			cmd.set_texture(0, 7, mv_view, *sampler);

			struct UBO
			{
				mat4 inv_view_projection;
				mat4 reprojection;
				vec2 inv_resolution;
				uvec2 resolution_minus_1;
				vec2 resolution;
				int32_t first_frame;
			};
			auto *ubo = cmd.allocate_typed_constant_data<UBO>(0, 8, 1);
			ubo->inv_view_projection = context.get_render_parameters().inv_view_projection;
			ubo->reprojection = context.get_render_parameters().prev_view_projection *
			                    context.get_render_parameters().inv_view_projection;
			ubo->inv_resolution.x = 1.0f / float(input_view.get_view_width());
			ubo->inv_resolution.y = 1.0f / float(input_view.get_view_height());
			ubo->resolution_minus_1.x = input_view.get_view_width() - 1;
			ubo->resolution_minus_1.y = input_view.get_view_height() - 1;
			ubo->resolution.x = float(input_view.get_view_width());
			ubo->resolution.y = float(input_view.get_view_height());
			ubo->first_frame = int(color_variance_hist_view == nullptr);

			cmd.dispatch((input_view.get_view_width() + 7) / 8, (input_view.get_view_height() + 7) / 8, 1);
		});
	}

	// EAW passes
	{
		auto &eaw_pass = graph.add_pass(tagcat("svgf-filter", tag), RENDER_GRAPH_QUEUE_COMPUTE_BIT);

		auto &color_variance = eaw_pass.add_texture_input(tagcat("svgf-color-variance", tag));
		auto &depth_input = eaw_pass.add_texture_input(depth);
		auto &normal_input = eaw_pass.add_texture_input(normal);

		auto &output0 = eaw_pass.add_storage_texture_output(tagcat("svgf-pass0", tag), filter_output_info);
		auto &output1 = eaw_pass.add_storage_texture_output(tagcat("svgf-pass1", tag), filter_output_info);
		auto &output2 = eaw_pass.add_storage_texture_output(output, filter_output_info);
		output0.add_image_usage(VK_IMAGE_USAGE_SAMPLED_BIT);
		output1.add_image_usage(VK_IMAGE_USAGE_SAMPLED_BIT);

		eaw_pass.set_build_render_pass([&](CommandBuffer &cmd)
		{
			cmd.set_program("builtin://shaders/post/svgf/variance_guided_filter.comp");
			cmd.set_specialization_constant_mask(0x7);

			auto &input_view = graph.get_physical_texture_resource(color_variance);
			auto &depth_view = graph.get_physical_texture_resource(depth_input);
			auto &normal_view = graph.get_physical_texture_resource(normal_input);
			auto &output0_view = graph.get_physical_texture_resource(output0);
			auto &output1_view = graph.get_physical_texture_resource(output1);
			auto &output2_view = graph.get_physical_texture_resource(output2);

			struct Push
			{
				uvec2 resolution_minus_1;
			} push = {};
			push.resolution_minus_1.x = input_view.get_view_width() - 1;
			push.resolution_minus_1.y = input_view.get_view_height() - 1;
			cmd.push_constants(&push, 0, sizeof(push));

			cmd.set_texture(0, 1, depth_view);
			cmd.set_texture(0, 2, normal_view);

			// Pass 0 - Step 1
			cmd.set_texture(0, 0, input_view);
			cmd.set_storage_texture(0, 3, output0_view);
			cmd.set_specialization_constant(0, 8);
			cmd.set_specialization_constant(1, 8);
			cmd.set_specialization_constant(2, 1);
			cmd.dispatch((input_view.get_view_width() + 7) / 8, (input_view.get_view_height() + 7) / 8, 1);

			cmd.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
			            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

			// Pass 1 - Step 2
			cmd.set_storage_texture(0, 3, output1_view);
			cmd.set_texture(0, 0, output0_view);
			cmd.set_specialization_constant(2, 2);
			cmd.dispatch((input_view.get_view_width() + 7) / 8, (input_view.get_view_height() + 7) / 8, 1);

			cmd.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

			// Pass 2 - Step 4
			cmd.set_storage_texture(0, 3, output2_view);
			cmd.set_texture(0, 0, output1_view);
			cmd.set_specialization_constant(0, 16);
			cmd.set_specialization_constant(1, 16);
			cmd.set_specialization_constant(2, 4);
			cmd.dispatch((input_view.get_view_width() + 15) / 16, (input_view.get_view_height() + 15) / 16, 1);

			cmd.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

			// Pass 3 - Step 8
			cmd.set_storage_texture(0, 3, output1_view);
			cmd.set_texture(0, 0, output2_view);
			cmd.set_specialization_constant(0, 8);
			cmd.set_specialization_constant(1, 8);
			cmd.set_specialization_constant(2, 8);
			cmd.dispatch((input_view.get_view_width() + 7) / 8, (input_view.get_view_height() + 7) / 8, 1);

			cmd.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

			// Pass 4 - Step 16. Completes 65x65 filter.
			cmd.set_storage_texture(0, 3, output2_view);
			cmd.set_texture(0, 0, output1_view);
			cmd.set_specialization_constant(0, 8);
			cmd.set_specialization_constant(1, 8);
			cmd.set_specialization_constant(2, 16);
			cmd.dispatch((input_view.get_view_width() + 7) / 8, (input_view.get_view_height() + 7) / 8, 1);
		});
	}
}

void SoftRTLightingRenderer::add_binary_denoiser_passes(RenderGraph &graph, RenderContext &context,
                                                        const std::string &tag,
                                                        const std::string &output,
                                                        const std::string &binary_result_buffer,
                                                        const std::string &depth, const std::string &normal,
                                                        const std::string &mv)
{
	AttachmentInfo shadowmap_u8;
	shadowmap_u8.format = VK_FORMAT_R8_UNORM;
	shadowmap_u8.size_class = InputRelative;
	shadowmap_u8.size_relative_name = depth;

	AttachmentInfo rg16f;
	rg16f.format = VK_FORMAT_R16G16_SFLOAT;
	rg16f.size_class = InputRelative;
	rg16f.size_relative_name = depth;

	AttachmentInfo b10r11g11f;
	b10r11g11f.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
	b10r11g11f.size_class = InputRelative;
	b10r11g11f.size_relative_name = depth;

	BufferInfo bufinfo = {};

	// FFX tile classification pass.
	{
		auto &classification_pass = graph.add_pass(tagcat("shadow-reprojected", tag), RENDER_GRAPH_QUEUE_COMPUTE_BIT);

		auto &depth_input = classification_pass.add_texture_input(depth);

		auto depth_dim = graph.get_resource_dimensions(depth_input);
		uint32_t num_tiles = (depth_dim.width + 7) / 8;
		num_tiles *= (depth_dim.height + 7) / 8;
		num_tiles *= 2;

		bufinfo.size = num_tiles * sizeof(uint32_t);
		bufinfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

		auto &mv_input = classification_pass.add_texture_input(mv);
		auto &normal_input = classification_pass.add_texture_input(normal);
		auto &scratch0 = classification_pass.add_storage_texture_output(tagcat("shadow-scratch-0", tag), rg16f);
		auto &scratch0_hist = classification_pass.add_history_input(tagcat("shadow-scratch-0", tag));
		auto &trace = classification_pass.add_storage_read_only_input(binary_result_buffer);
		auto &metadata = classification_pass.add_storage_output(tagcat("shadow-tile-metadata", tag), bufinfo);
		auto &depth_hist_input = classification_pass.add_history_input(depth);
		auto &moments = classification_pass.add_storage_texture_output(tagcat("shadow-moments", tag), b10r11g11f);
		auto &moments_hist = classification_pass.add_history_input(tagcat("shadow-moments", tag));

		classification_pass.set_build_render_pass([&](CommandBuffer &cmd)
		{
			TileClassificationResources resources = {};

			resources.depth = &graph.get_physical_texture_resource(depth_input);
			resources.mv = &graph.get_physical_texture_resource(mv_input);
			resources.normal = &graph.get_physical_texture_resource(normal_input);
			resources.history = graph.get_physical_history_texture_resource(scratch0_hist);
			resources.depth_history = graph.get_physical_history_texture_resource(depth_hist_input);
			resources.raw_trace_buffer = &graph.get_physical_buffer_resource(trace);
			resources.tile_metadata = &graph.get_physical_buffer_resource(metadata);
			resources.reprojection_results = &graph.get_physical_texture_resource(scratch0);
			resources.moments = &graph.get_physical_texture_resource(moments);
			resources.moments_history = graph.get_physical_history_texture_resource(moments_hist);

			tile_classification_directional_shadows_rt(cmd, context, resources);
		});
	}

	// Denoise
	{
		auto &denoise_pass = graph.add_pass(tagcat("shadow-denoised", tag), RENDER_GRAPH_QUEUE_COMPUTE_BIT);

		auto &depth_input = denoise_pass.add_texture_input(depth);
		auto &normal_input = denoise_pass.add_texture_input(normal);
		auto &metadata = denoise_pass.add_storage_read_only_input(tagcat("shadow-tile-metadata", tag));
		auto &scratch0 = denoise_pass.add_texture_input(tagcat("shadow-scratch-0", tag));
		auto &scratch1 = denoise_pass.add_storage_texture_output(tagcat("shadow-scratch-1", tag), rg16f);
		auto &scratch2 = denoise_pass.add_storage_texture_output(tagcat("shadow-scratch-2", tag), rg16f);
		auto &output_tex = denoise_pass.add_storage_texture_output(output, shadowmap_u8);

		scratch1.add_image_usage(VK_IMAGE_USAGE_SAMPLED_BIT);
		scratch2.add_image_usage(VK_IMAGE_USAGE_SAMPLED_BIT);

		denoise_pass.set_build_render_pass([&](CommandBuffer &cmd)
		{
			FilterResources resources = {};

			resources.depth = &graph.get_physical_texture_resource(depth_input);
			resources.normal = &graph.get_physical_texture_resource(normal_input);
			resources.tile_metadata = &graph.get_physical_buffer_resource(metadata);
			resources.scratch0 = &graph.get_physical_texture_resource(scratch0);
			resources.scratch1 = &graph.get_physical_texture_resource(scratch1);
			resources.scratch2 = &graph.get_physical_texture_resource(scratch2);
			resources.output = &graph.get_physical_texture_resource(output_tex);

			filter_soft_shadows_rt(cmd, context, resources);
		});
	}
}

#define SVGF_DENOISE 1

void SoftRTLightingRenderer::add_environment_hemisphere_sample_pass(
		RenderGraph &graph, Scene &scene, RenderContext &context,
		const std::string &tag,
		const std::string &output_diffuse,
		const std::string &output_specular,
		const std::string &depth,
		const std::string &base_color,
		const std::string &normal,
		const std::string &pbr,
		const std::string &mv)
{
	AttachmentInfo color_info = {};
	color_info.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
	color_info.size_class = SizeClass::InputRelative;
	color_info.size_relative_name = depth;

	// Raw 1spp trace.
	{
		auto &trace_pass = graph.add_pass(tagcat("hemisphere-trace", tag), RENDER_GRAPH_QUEUE_COMPUTE_BIT);
		scene.add_render_pass_dependencies(graph, trace_pass, RenderPassCreator::GEOMETRY_BIT |
		                                                      RenderPassCreator::MATERIAL_BIT);

		auto &depth_input = trace_pass.add_texture_input(depth);
		auto &base_color_input = trace_pass.add_texture_input(base_color);
		auto &normal_input = trace_pass.add_texture_input(normal);
		auto &pbr_input = trace_pass.add_texture_input(pbr);

#if !SVGF_DENOISE
		auto &diffuse_output = trace_pass.add_storage_texture_output(output_diffuse, color_info);
		auto &specular_output = trace_pass.add_storage_texture_output(output_specular, color_info);
#else
		auto &diffuse_output = trace_pass.add_storage_texture_output(tagcat("hemisphere-diffuse", tag), color_info);
		auto &specular_output = trace_pass.add_storage_texture_output(tagcat("hemisphere-specular", tag), color_info);
#endif

		diffuse_output.add_image_usage(VK_IMAGE_USAGE_TRANSFER_DST_BIT);
		specular_output.add_image_usage(VK_IMAGE_USAGE_TRANSFER_DST_BIT);

		uint32_t environment_seed = 0;

		trace_pass.set_build_render_pass([&, environment_seed](CommandBuffer &cmd) mutable
		{
			const auto *tlas = context.get_scene_transform_parameters()->get_tlas();
			auto *indirect = cmd.get_device().get_resource_manager().get_indirect_buffer();
			auto *index = cmd.get_device().get_resource_manager().get_index_buffer();
			auto *attribute = cmd.get_device().get_resource_manager().get_attribute_buffer();

			auto &diffuse_view = graph.get_physical_texture_resource(diffuse_output);
			auto &specular_view = graph.get_physical_texture_resource(specular_output);
			auto &depth_view = graph.get_physical_texture_resource(depth_input);
			auto &base_color_view = graph.get_physical_texture_resource(base_color_input);
			auto &normal_view = graph.get_physical_texture_resource(normal_input);
			auto &pbr_view = graph.get_physical_texture_resource(pbr_input);

			if (!tlas || !indirect || !index || !attribute)
			{
				cmd.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, VK_PIPELINE_STAGE_2_CLEAR_BIT,
				            VK_ACCESS_TRANSFER_WRITE_BIT);
				cmd.clear_image(diffuse_view.get_image(), {});
				cmd.clear_image(specular_view.get_image(), {});
				cmd.barrier(VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
				            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
				return;
			}

			cmd.set_program("builtin://shaders/lights/rt_sample_hemisphere.comp");

			GRANITE_MATERIAL_MANAGER()->set_bindless(cmd, 1);
			cmd.set_rtas(0, 0, *tlas);
			cmd.set_sampler(0, 1, StockSampler::LinearWrap);
			cmd.set_sampler(0, 2, StockSampler::LinearClamp);

			struct EnvironmentPush
			{
				alignas(16) mat4 inv_view_projection;
				alignas(16) vec3 camera_pos;
				alignas(16) vec3 camera_front;
				alignas(16) vec3 environment_color; // TODO: Replace with cubemap.
				alignas(8) vec2 inv_resolution;
				uint seed;
			} environment_push = {};

			cmd.set_storage_buffer(0, 3, *indirect);
			cmd.set_storage_buffer(0, 4, *index);
			cmd.set_storage_buffer(0, 5, *attribute);
			cmd.set_texture(0, 6, base_color_view);
			cmd.set_texture(0, 7, normal_view);
			cmd.set_texture(0, 8, pbr_view);
			cmd.set_texture(0, 9, depth_view);
			cmd.set_storage_texture(0, 10, diffuse_view);
			cmd.set_storage_texture(0, 11, specular_view);

			auto *blue = cmd.get_device().get_resource_manager().get_image_view_blocking(GRANITE_COMMON_RENDERER_DATA()->blue_noise_table);
			cmd.set_texture(0, 12, *blue);

			environment_push.inv_view_projection = context.get_render_parameters().inv_view_projection;
			environment_push.camera_pos = context.get_render_parameters().camera_position;
			environment_push.camera_front = context.get_render_parameters().camera_front;
			environment_push.environment_color = vec3(8, 9, 10);
			environment_push.inv_resolution.x = 1.0f / float(depth_view.get_view_width());
			environment_push.inv_resolution.y = 1.0f / float(depth_view.get_view_height());
			environment_push.seed = environment_seed++;
			cmd.push_constants(&environment_push, 0, sizeof(environment_push));

			cmd.dispatch((depth_view.get_view_width() + 7) / 8, (depth_view.get_view_height() + 7) / 8, 1);
		});
	}

#if SVGF_DENOISE
	// Add SVGF.
	{
		add_svgf_denoiser_passes(graph, context, tagcat(tag, "diffuse"), output_diffuse,
								 tagcat("hemisphere-diffuse", tag), depth, normal, mv);

		add_svgf_denoiser_passes(graph, context, tagcat(tag, "specular"), output_specular,
								 tagcat("hemisphere-specular", tag), depth, normal, mv);
	}
#endif
}

void SoftRTLightingRenderer::add_environment_indirect_sample_pass(
		RenderGraph &graph, Scene &scene, RenderContext &context,
		const std::string &tag,
		const std::string &output_diffuse,
		const std::string &output_specular,
		const std::string &depth,
		const std::string &base_color,
		const std::string &normal,
		const std::string &pbr,
		const std::string &mv)
{
	AttachmentInfo color_info = {};
	color_info.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
	color_info.size_class = SizeClass::InputRelative;
	color_info.size_relative_name = depth;

	// Raw path trace.
	{
		auto &trace_pass = graph.add_pass(tagcat("indirect-trace", tag), RENDER_GRAPH_QUEUE_COMPUTE_BIT);
		scene.add_render_pass_dependencies(graph, trace_pass, RenderPassCreator::GEOMETRY_BIT | RenderPassCreator::MATERIAL_BIT);

		auto &depth_input = trace_pass.add_texture_input(depth);
		auto &base_color_input = trace_pass.add_texture_input(base_color);
		auto &normal_input = trace_pass.add_texture_input(normal);
		auto &pbr_input = trace_pass.add_texture_input(pbr);

#if !SVGF_DENOISE
		auto &diffuse_output = trace_pass.add_storage_texture_output(output_diffuse, color_info);
		auto &specular_output = trace_pass.add_storage_texture_output(output_specular, color_info);
#else
		auto &diffuse_output = trace_pass.add_storage_texture_output(tagcat("indirect-diffuse", tag), color_info);
		auto &specular_output = trace_pass.add_storage_texture_output(tagcat("indirect-specular", tag), color_info);
#endif

		diffuse_output.add_image_usage(VK_IMAGE_USAGE_TRANSFER_DST_BIT);
		specular_output.add_image_usage(VK_IMAGE_USAGE_TRANSFER_DST_BIT);

		uint32_t indirect_seed = 0;

		trace_pass.set_build_render_pass([&, indirect_seed](CommandBuffer &cmd) mutable
		{
			const auto *tlas = context.get_scene_transform_parameters()->get_tlas();
			auto *indirect = cmd.get_device().get_resource_manager().get_indirect_buffer();
			auto *index = cmd.get_device().get_resource_manager().get_index_buffer();
			auto *attribute = cmd.get_device().get_resource_manager().get_attribute_buffer();

			auto &diffuse_view = graph.get_physical_texture_resource(diffuse_output);
			auto &specular_view = graph.get_physical_texture_resource(specular_output);
			auto &depth_view = graph.get_physical_texture_resource(depth_input);
			auto &base_color_view = graph.get_physical_texture_resource(base_color_input);
			auto &normal_view = graph.get_physical_texture_resource(normal_input);
			auto &pbr_view = graph.get_physical_texture_resource(pbr_input);

			if (!tlas || !indirect || !index || !attribute)
			{
				cmd.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, VK_PIPELINE_STAGE_2_CLEAR_BIT,
				            VK_ACCESS_TRANSFER_WRITE_BIT);
				cmd.clear_image(diffuse_view.get_image(), {});
				cmd.clear_image(specular_view.get_image(), {});
				cmd.barrier(VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
				            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
				return;
			}

			cmd.set_program("builtin://shaders/lights/rt_sample_path.comp");

			GRANITE_MATERIAL_MANAGER()->set_bindless(cmd, 1);
			cmd.set_rtas(0, 0, *tlas);
			cmd.set_sampler(0, 1, StockSampler::LinearWrap);
			cmd.set_sampler(0, 2, StockSampler::LinearClamp);

			struct EnvironmentPush
			{
				alignas(16) mat4 inv_view_projection;
				alignas(16) vec3 camera_pos;
				alignas(16) vec3 camera_front;
				alignas(16) vec3 environment_color; // TODO: Replace with cubemap.
				alignas(16) vec3 sun_color;
				alignas(16) vec3 sun_direction;
				alignas(8) vec2 inv_resolution;
				uint seed;
			};

			cmd.set_storage_buffer(0, 3, *indirect);
			cmd.set_storage_buffer(0, 4, *index);
			cmd.set_storage_buffer(0, 5, *attribute);
			cmd.set_texture(0, 6, base_color_view);
			cmd.set_texture(0, 7, normal_view);
			cmd.set_texture(0, 8, pbr_view);
			cmd.set_texture(0, 9, depth_view);
			cmd.set_storage_texture(0, 10, diffuse_view);
			cmd.set_storage_texture(0, 11, specular_view);

			auto *blue = cmd.get_device().get_resource_manager().get_image_view_blocking(
				GRANITE_COMMON_RENDERER_DATA()->blue_noise_table);
			cmd.set_texture(0, 13, *blue);

			auto &environment_push = *cmd.allocate_typed_constant_data<EnvironmentPush>(0, 12, 1);

			environment_push.inv_view_projection = context.get_render_parameters().inv_view_projection;
			environment_push.camera_pos = context.get_render_parameters().camera_position;
			environment_push.camera_front = context.get_render_parameters().camera_front;
			environment_push.environment_color = vec3(8, 9, 10);
			environment_push.sun_color = context.get_lighting_parameters()->directional.color;
			environment_push.sun_direction = context.get_lighting_parameters()->directional.direction;
			environment_push.inv_resolution.x = 1.0f / float(depth_view.get_view_width());
			environment_push.inv_resolution.y = 1.0f / float(depth_view.get_view_height());
			environment_push.seed = indirect_seed++;

			cmd.dispatch((depth_view.get_view_width() + 7) / 8, (depth_view.get_view_height() + 7) / 8, 1);
		});
	}

	// Add SVGF.
#if SVGF_DENOISE
	{
		add_svgf_denoiser_passes(graph, context, tagcat(tag, "indirect-diffuse"), output_diffuse,
								 tagcat("indirect-diffuse", tag), depth, normal, mv);

		add_svgf_denoiser_passes(graph, context, tagcat(tag, "indirect-specular"), output_specular,
								 tagcat("indirect-specular", tag), depth, normal, mv);
	}
#endif
}

void SoftRTLightingRenderer::add_environment_hemisphere_restir_pass(
		RenderGraph &graph, Scene &scene, RenderContext &context,
		const std::string &tag,
		const std::string &output_diffuse,
		const std::string &output_specular,
		const std::string &depth,
		const std::string &base_color,
		const std::string &normal,
		const std::string &pbr,
		const std::string &mv)
{
	AttachmentInfo att_info = {};
	att_info.format = VK_FORMAT_R32G32_UINT;
	att_info.size_class = SizeClass::InputRelative;
	att_info.size_relative_name = depth;
	att_info.aux_usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;

	AttachmentInfo color_info = {};
	color_info.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
	color_info.size_class = SizeClass::InputRelative;
	color_info.size_relative_name = depth;

	// Trace and temporal accumulation.
	{
		auto &trace_pass = graph.add_pass(tagcat("restir-trace", tag), RENDER_GRAPH_QUEUE_COMPUTE_BIT);
		scene.add_render_pass_dependencies(graph, trace_pass, RenderPassCreator::GEOMETRY_BIT);

		auto &depth_input = trace_pass.add_texture_input(depth);
		auto &base_color_input = trace_pass.add_texture_input(base_color);
		auto &normal_input = trace_pass.add_texture_input(normal);
		auto &pbr_input = trace_pass.add_texture_input(pbr);
		auto &mv_input = trace_pass.add_texture_input(mv);
		auto &trace_output = trace_pass.add_storage_texture_output(tagcat("restir-trace", tag), att_info);
		auto &trace_output_hist = trace_pass.add_history_input(tagcat("restir", tag));
		auto &normal_input_hist = trace_pass.add_history_input(normal);
		auto &depth_input_hist = trace_pass.add_history_input(depth);

		uint32_t environment_seed = 0;

		trace_pass.set_build_render_pass([&, environment_seed](CommandBuffer &cmd) mutable
		{
			const auto *tlas = context.get_scene_transform_parameters()->get_tlas();
			auto *indirect = cmd.get_device().get_resource_manager().get_indirect_buffer();
			auto *index = cmd.get_device().get_resource_manager().get_index_buffer();
			auto *attribute = cmd.get_device().get_resource_manager().get_attribute_buffer();

			auto &trace = graph.get_physical_texture_resource(trace_output);
			auto &depth_view = graph.get_physical_texture_resource(depth_input);
			auto &base_color_view = graph.get_physical_texture_resource(base_color_input);
			auto &normal_view = graph.get_physical_texture_resource(normal_input);
			auto &pbr_view = graph.get_physical_texture_resource(pbr_input);
			auto &mv_view = graph.get_physical_texture_resource(mv_input);
			auto *trace_hist = graph.get_physical_history_texture_resource(trace_output_hist);
			auto *normal_hist_view = graph.get_physical_history_texture_resource(normal_input_hist);
			auto *depth_hist_view = graph.get_physical_history_texture_resource(depth_input_hist);

			if (!tlas || !indirect || !index || !attribute)
			{
				cmd.image_barrier(trace.get_image(), VK_IMAGE_LAYOUT_UNDEFINED,
								  trace.get_image().get_layout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
								  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
								  VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
				cmd.clear_image(trace.get_image(), {});
				cmd.image_barrier(trace.get_image(),
								  trace.get_image().get_layout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
								  trace.get_image().get_layout(VK_IMAGE_LAYOUT_GENERAL),
								  VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
								  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
				return;
			}

			cmd.set_program("builtin://shaders/lights/restir_init_ris_reservoir.comp");

			GRANITE_MATERIAL_MANAGER()->set_bindless(cmd, 1);
			cmd.set_rtas(0, 0, *tlas);
			cmd.set_sampler(0, 1, StockSampler::LinearWrap);
			cmd.set_sampler(0, 2, StockSampler::LinearClamp);

			struct EnvironmentPush
			{
				alignas(16) mat4 inv_view_projection;
				alignas(16) mat4 reprojection;
				alignas(16) vec3 camera_pos;
				uint32_t seed;
				alignas(16) vec3 camera_front;
				uint32_t history_valid;
				alignas(16) vec3 environment_color; // TODO: Replace with cubemap.
				alignas(8) vec2 inv_resolution;
				alignas(8) vec2 resolution;
			};

			cmd.set_storage_buffer(0, 3, *indirect);
			cmd.set_storage_buffer(0, 4, *index);
			cmd.set_storage_buffer(0, 5, *attribute);
			cmd.set_texture(0, 6, base_color_view);
			cmd.set_texture(0, 7, normal_view);
			cmd.set_texture(0, 8, pbr_view);
			cmd.set_texture(0, 9, depth_view);
			cmd.set_texture(0, 10, mv_view);
			cmd.set_texture(0, 11, trace_hist ? *trace_hist : trace);
			cmd.set_storage_texture(0, 12, trace);
			cmd.set_texture(0, 13, normal_hist_view ? *normal_hist_view : normal_view);
			cmd.set_texture(0, 14, depth_hist_view ? *depth_hist_view : depth_view);

			auto &environment_push = *cmd.allocate_typed_constant_data<EnvironmentPush>(0, 15, 1);

			environment_push.inv_view_projection = context.get_render_parameters().inv_view_projection;
			environment_push.reprojection = context.get_render_parameters().prev_view_projection *
			                                context.get_render_parameters().inv_view_projection;
			environment_push.camera_pos = context.get_render_parameters().camera_position;
			environment_push.camera_front = context.get_render_parameters().camera_front;
			environment_push.environment_color = vec3(8, 9, 10);
			environment_push.inv_resolution.x = 1.0f / float(depth_view.get_view_width());
			environment_push.inv_resolution.y = 1.0f / float(depth_view.get_view_height());
			environment_push.resolution.x = float(depth_view.get_view_width());
			environment_push.resolution.y = float(depth_view.get_view_height());
			environment_push.seed = environment_seed++;
			environment_push.history_valid = trace_hist != nullptr;

			cmd.dispatch((depth_view.get_view_width() + 7) / 8, (depth_view.get_view_height() + 7) / 8, 1);
		});
	}

	// Spatial accumulation
	// This should ensure a very rapid explosion in PDF sampling.
	{
		auto &accumulate_pass = graph.add_pass(tagcat("restir-spatial", tag), RENDER_GRAPH_QUEUE_COMPUTE_BIT);
		auto &depth_input = accumulate_pass.add_texture_input(depth);
		auto &base_color_input = accumulate_pass.add_texture_input(base_color);
		auto &normal_input = accumulate_pass.add_texture_input(normal);
		auto &pbr_input = accumulate_pass.add_texture_input(pbr);
		auto &trace_input = accumulate_pass.add_texture_input(tagcat("restir-trace", tag));
		auto &trace_output = accumulate_pass.add_storage_texture_output(tagcat("restir", tag), att_info);

#if 0
		auto &diff_output = accumulate_pass.add_storage_texture_output(output_diffuse, color_info);
		auto &spec_output = accumulate_pass.add_storage_texture_output(output_specular, color_info);
#else
		auto &diff_output = accumulate_pass.add_storage_texture_output(tagcat("restir-diffuse", tag), color_info);
		auto &spec_output = accumulate_pass.add_storage_texture_output(tagcat("restir-specular", tag), color_info);
#endif

		uint32_t environment_seed = 1000000;
		accumulate_pass.set_build_render_pass([&, environment_seed](CommandBuffer &cmd) mutable
		{
			auto &out_trace = graph.get_physical_texture_resource(trace_output);
			auto &in_trace = graph.get_physical_texture_resource(trace_input);
			auto &depth_view = graph.get_physical_texture_resource(depth_input);
			auto &base_color_view = graph.get_physical_texture_resource(base_color_input);
			auto &normal_view = graph.get_physical_texture_resource(normal_input);
			auto &pbr_view = graph.get_physical_texture_resource(pbr_input);
			auto &diff_view = graph.get_physical_texture_resource(diff_output);
			auto &spec_view = graph.get_physical_texture_resource(spec_output);

			cmd.set_program("builtin://shaders/lights/restir_update_reservoir_spatial.comp");

			struct EnvironmentPush
			{
				alignas(16) mat4 inv_view_projection;
				alignas(16) vec3 camera_pos;
				alignas(16) vec3 camera_front;
				alignas(16) vec3 environment_color; // TODO: Replace with cubemap.
				alignas(8) vec2 inv_resolution;
				uint32_t seed;
			} environment_push = {};

			environment_push.inv_view_projection = context.get_render_parameters().inv_view_projection;
			environment_push.camera_pos = context.get_render_parameters().camera_position;
			environment_push.camera_front = context.get_render_parameters().camera_front;
			environment_push.environment_color = vec3(8, 9, 10);
			environment_push.inv_resolution.x = 1.0f / float(depth_view.get_view_width());
			environment_push.inv_resolution.y = 1.0f / float(depth_view.get_view_height());
			environment_push.seed = environment_seed++;
			cmd.push_constants(&environment_push, 0, sizeof(environment_push));

			cmd.set_texture(0, 0, in_trace);
			cmd.set_storage_texture(0, 1, out_trace);

			cmd.set_texture(0, 2, base_color_view);
			cmd.set_texture(0, 3, normal_view);
			cmd.set_texture(0, 4, pbr_view);
			cmd.set_texture(0, 5, depth_view);

			cmd.set_storage_texture(0, 6, diff_view);
			cmd.set_storage_texture(0, 7, spec_view);

			cmd.dispatch((depth_view.get_view_width() + 7) / 8, (depth_view.get_view_height() + 7) / 8, 1);
		});
	}

	// Add SVGF.
	{
		add_svgf_denoiser_passes(graph, context, tagcat(tag, "diffuse"), output_diffuse,
		                         tagcat("restir-diffuse", tag), depth, normal, mv);

		add_svgf_denoiser_passes(graph, context, tagcat(tag, "specular"), output_specular,
								 tagcat("restir-specular", tag), depth, normal, mv);
	}
}

void SoftRTLightingRenderer::add_ambient_occlusion_pass_rt(RenderGraph &graph, Scene &scene, RenderContext &context,
                                                           const std::string &output,
                                                           const std::string &depth, const std::string &normal,
                                                           const std::string &mv)
{
	BufferInfo bufinfo = {};

	// Raw trace, 1 ray per pixel.
	{
		auto &trace_pass = graph.add_pass("ao-trace", RENDER_GRAPH_QUEUE_COMPUTE_BIT);
		auto &depth_input = trace_pass.add_texture_input(depth);
		auto &normal_input = trace_pass.add_texture_input(normal);

		auto depth_dim = graph.get_resource_dimensions(depth_input);
		uint32_t num_tiles = (depth_dim.width + 7) / 8;
		num_tiles *= (depth_dim.height + 7) / 8;
		num_tiles *= 2;

		bufinfo.size = num_tiles * sizeof(uint32_t);
		bufinfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		auto &trace = trace_pass.add_storage_output("ao-trace", bufinfo);

		uint32_t ao_seed = 0;
		trace_pass.set_build_render_pass([&, ao_seed](CommandBuffer &cmd) mutable
		{
			auto &out_buffer = graph.get_physical_buffer_resource(trace);
			auto &depth_view = graph.get_physical_texture_resource(depth_input);
			auto &normal_view = graph.get_physical_texture_resource(normal_input);
			render_ambient_occlusion_rt(cmd, context, out_buffer, depth_view, normal_view, ao_seed++);
		});

		scene.add_render_pass_dependencies(graph, trace_pass,
										   RenderPassCreator::GEOMETRY_BIT |
										   RenderPassCreator::MATERIAL_BIT);
	}

	add_binary_denoiser_passes(graph, context, "ao", output, "ao-trace", depth, normal, mv);
}

void SoftRTLightingRenderer::add_directional_shadows_pass_rt(
		RenderGraph &graph, Scene &scene, RenderContext &context,
		const std::string &output,
		const std::string &depth, const std::string &normal,
		const std::string &mv)
{
	BufferInfo bufinfo = {};

	// Raw trace, 1 ray per pixel.
	{
		auto &trace_pass = graph.add_pass("shadow-trace", RENDER_GRAPH_QUEUE_COMPUTE_BIT);

		auto &depth_input = trace_pass.add_texture_input(depth);

		auto depth_dim = graph.get_resource_dimensions(depth_input);
		uint32_t num_tiles = (depth_dim.width + 7) / 8;
		num_tiles *= (depth_dim.height + 7) / 8;
		num_tiles *= 2;

		bufinfo.size = num_tiles * sizeof(uint32_t);
		bufinfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		auto &output_buf = trace_pass.add_storage_output("shadow-trace", bufinfo);

		uint32_t shadow_seed = 0;
		trace_pass.set_build_render_pass([&, shadow_seed](CommandBuffer &cmd) mutable
		{
			auto &out_buffer = graph.get_physical_buffer_resource(output_buf);
			auto &depth_view = graph.get_physical_texture_resource(depth_input);
			render_directional_shadows_rt(cmd, context, out_buffer, depth_view, shadow_seed++);
		});

		scene.add_render_pass_dependencies(graph, trace_pass,
		                                   RenderPassCreator::GEOMETRY_BIT |
		                                   RenderPassCreator::MATERIAL_BIT);
	}

	add_binary_denoiser_passes(graph, context, "directional", output, "shadow-trace", depth, normal, mv);
}

void DeferredLightRenderer::render_light(Vulkan::CommandBuffer &cmd, const RenderContext &context,
                                         Renderer::RendererOptionFlags flags)
{
	cmd.set_quad_state();
	cmd.set_input_attachments(3, 0);
	cmd.set_blend_enable(true);
	cmd.set_blend_factors(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
	cmd.set_blend_op(VK_BLEND_OP_ADD);
	CommandBufferUtil::set_fullscreen_quad_vertex_state(cmd);

	cmd.set_sampler(0, BINDING_GLOBAL_LINEAR_SAMPLER, StockSampler::LinearClamp);
	cmd.set_sampler(0, BINDING_GLOBAL_SHADOW_SAMPLER, StockSampler::LinearShadow);

	auto &device = cmd.get_device();
	auto *program = device.get_shader_manager().register_graphics("builtin://shaders/lights/directional.vert",
	                                                              "builtin://shaders/lights/directional.frag");

	auto &light = *context.get_lighting_parameters();
	auto &vk11 = device.get_device_features().vk11_props;

	std::vector<std::pair<std::string, int>> defines;
	if (light.shadows && light.shadows->get_create_info().layers > 1)
	{
		defines.emplace_back("SHADOW_CASCADES", 1);
		if ((vk11.subgroupSupportedOperations & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT) != 0 &&
		    (vk11.subgroupSupportedStages & VK_SHADER_STAGE_FRAGMENT_BIT) != 0 &&
		    !ImplementationQuirks::get().force_no_subgroups)
		{
			// For cascaded shadows.
			defines.emplace_back("SUBGROUP_OPS", 1);
		}
	}

	if (light.shadows)
	{
		defines.emplace_back("SHADOWS", 1);

		if (light.shadows->get_format() == VK_FORMAT_R16_SFLOAT ||
		    light.shadows->get_format() == VK_FORMAT_R8_UNORM)
		{
			defines.emplace_back("SHADOWS_PRECOMPUTED", 1);
		}
		else
		{
			if (!format_has_depth_or_stencil_aspect(light.shadows->get_format()))
				defines.emplace_back("DIRECTIONAL_SHADOW_VSM", 1);
			else if (flags & Renderer::SHADOW_PCF_KERNEL_WIDE_BIT)
				defines.emplace_back("SHADOW_MAP_PCF_KERNEL_WIDE", 1);
		}
	}

	bool cluster_volumetric_diffuse = light.cluster && light.cluster->clusterer_has_volumetric_diffuse();
	if (!cluster_volumetric_diffuse && !light.environment_indirect_diffuse && !light.environment_indirect_specular)
	{
		defines.emplace_back("VOLUMETRIC_DIFFUSE_FALLBACK", 1);
		if (light.ambient_occlusion)
			defines.emplace_back("AMBIENT_OCCLUSION", 1);
	}

	auto *variant = program->register_variant(defines);
	cmd.set_program(variant->get_program());
	cmd.set_depth_test(true, false);
	cmd.set_depth_compare(VK_COMPARE_OP_NOT_EQUAL);

	auto *brdf = device.get_resource_manager().get_image_view_blocking(GRANITE_COMMON_RENDERER_DATA()->brdf_tables);
	VK_ASSERT(brdf);
	cmd.set_texture(0, BINDING_GLOBAL_BRDF_TABLE, *brdf, Vulkan::StockSampler::LinearClamp);

	if (light.shadows)
	{
		auto sampler = format_has_depth_or_stencil_aspect(light.shadows->get_format()) ? StockSampler::LinearShadow
		                                                                               : StockSampler::LinearClamp;
		cmd.set_texture(0, BINDING_GLOBAL_DIRECTIONAL_SHADOW, *light.shadows, sampler);
	}

	if (light.ambient_occlusion)
		cmd.set_texture(0, BINDING_GLOBAL_AMBIENT_OCCLUSION, *light.ambient_occlusion, Vulkan::StockSampler::LinearClamp);

	struct DirectionalLightPush
	{
		alignas(16) vec4 inv_view_proj_col2;
		alignas(16) vec3 color;
		alignas(16) vec3 camera_pos;
		alignas(16) vec3 direction;
		alignas(4) float cascade_log_bias;
		alignas(16) vec3 camera_front;
		alignas(8) vec2 inv_resolution;
	} push;

	struct DirectionalLightUBO
	{
		mat4 inv_view_projection;
		mat4 transforms[NumShadowCascades];
	};
	auto *ubo = static_cast<DirectionalLightUBO *>(cmd.allocate_constant_data(0, 0, sizeof(DirectionalLightUBO)));
	ubo->inv_view_projection = context.get_render_parameters().inv_view_projection;
	for (int i = 0; i < NumShadowCascades; i++)
		ubo->transforms[i] = light.shadow.transforms[i];

	push.inv_view_proj_col2 = context.get_render_parameters().inv_view_projection[2];
	push.color = light.directional.color;
	push.direction = light.directional.direction;
	push.cascade_log_bias = light.shadow.cascade_log_bias;

	push.camera_pos = context.get_render_parameters().camera_position;
	push.camera_front = context.get_render_parameters().camera_front;
	push.inv_resolution.x = 1.0f / cmd.get_viewport().width;
	push.inv_resolution.y = 1.0f / cmd.get_viewport().height;
	cmd.push_constants(&push, 0, sizeof(push));

	CommandBufferUtil::draw_fullscreen_quad(cmd);

	// Clustered lighting.
	if (light.cluster && light.cluster->get_cluster_bitmask_buffer())
	{
		struct ClusterPush
		{
			alignas(16) vec4 inv_view_proj_col2;
			alignas(16) vec3 camera_pos;
			alignas(8) vec2 inv_resolution;
		};

		ClusterPush cluster_push = {
			context.get_render_parameters().inv_view_projection[2],
			context.get_render_parameters().camera_position,
			vec2(1.0f / cmd.get_viewport().width, 1.0f / cmd.get_viewport().height),
		};

		std::vector<std::pair<std::string, int>> cluster_defines;
		if (light.cluster->get_cluster_bindless_set())
		{
			cluster_defines.emplace_back("POSITIONAL_LIGHTS_SHADOW", 1);
			if (light.cluster->get_shadow_type() == LightClusterer::ShadowType::VSM)
				cluster_defines.emplace_back("POSITIONAL_SHADOW_VSM", 1);
			else if (flags & Renderer::SHADOW_PCF_KERNEL_WIDE_BIT)
				cluster_defines.emplace_back("SHADOW_MAP_PCF_KERNEL_WIDE", 1);
		}

		if (light.cluster->get_cluster_bindless_set())
		{
			if (cluster_volumetric_diffuse)
			{
				cluster_defines.emplace_back("VOLUMETRIC_DIFFUSE", 1);
				if (light.volumetric_diffuse)
				{
					cmd.set_buffer_view(0, BINDING_GLOBAL_VOLUMETRIC_DIFFUSE_FALLBACK_VOLUME,
					                    light.volumetric_diffuse->get_fallback_volume_view());
				}
			}

			if (light.ambient_occlusion)
				cluster_defines.emplace_back("AMBIENT_OCCLUSION", 1);
		}

		cmd.set_program("builtin://shaders/lights/clustering.vert",
		                "builtin://shaders/lights/clustering.frag",
		                cluster_defines);

		cmd.push_constants(&cluster_push, 0, sizeof(cluster_push));
		set_cluster_parameters_bindless(cmd, *light.cluster);
		CommandBufferUtil::draw_fullscreen_quad(cmd);
	}

	// Skip fog for non-reflection passes.
	if (light.volumetric_fog != nullptr)
	{
		struct Fog
		{
			vec4 inv_z;
			float slice_z_log2_scale;
		} fog;

		fog.inv_z = vec4(context.get_render_parameters().inv_projection[2].zw(),
		                 context.get_render_parameters().inv_projection[3].zw());
		fog.slice_z_log2_scale = light.volumetric_fog->get_slice_z_log2_scale();
		cmd.push_constants(&fog, 0, sizeof(fog));

		cmd.set_texture(2, 0, light.volumetric_fog->get_view(), StockSampler::LinearClamp);
		cmd.set_program("builtin://shaders/lights/volumetric_fog.vert", "builtin://shaders/lights/volumetric_fog.frag");
		cmd.set_blend_factors(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_ALPHA);
		// Always render volumetric fog.
		cmd.set_depth_test(false, false);
		CommandBufferUtil::draw_fullscreen_quad(cmd);
	}
	else if (light.fog.falloff > 0.0f)
	{
		struct Fog
		{
			mat4 inv_view_proj;
			vec4 camera_pos;
			vec4 color_falloff;
		} fog;

		fog.inv_view_proj = context.get_render_parameters().inv_view_projection;
		fog.camera_pos = vec4(context.get_render_parameters().camera_position, 0.0f);
		fog.color_falloff = vec4(light.fog.color, light.fog.falloff);
		cmd.push_constants(&fog, 0, sizeof(fog));

		cmd.set_blend_factors(VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_SRC_ALPHA);
		cmd.set_program("builtin://shaders/lights/fog.vert", "builtin://shaders/lights/fog.frag");
		CommandBufferUtil::draw_fullscreen_quad(cmd);
	}

	// Pre-filtered light contribution. It needs to be done separately since denoising requires
	// pre-modulated albedo.
	if (light.environment_diffuse && light.environment_specular)
	{
		cmd.set_texture(3, 4, *light.environment_diffuse);
		cmd.set_texture(3, 5, *light.environment_specular);
		bool has_indirect = light.environment_indirect_diffuse && light.environment_indirect_specular;

		if (has_indirect)
		{
			cmd.set_texture(3, 6, *light.environment_indirect_diffuse);
			cmd.set_texture(3, 7, *light.environment_indirect_specular);
		}

		cmd.set_program("builtin://shaders/lights/directional.vert",
		                "builtin://shaders/lights/environment.frag",
		                {{ "INDIRECT_CONTRIBUTION", int(has_indirect) }});
		CommandBufferUtil::draw_fullscreen_quad(cmd);
	}
	else
	{
		// Direct sampling. Only really useful for debugging.
		const auto *tlas = context.get_scene_transform_parameters()->get_tlas();
		if (tlas)
		{
			struct EnvironmentPush
			{
				alignas(16) vec4 inv_view_proj_col2;
				alignas(16) vec3 camera_pos;
				alignas(16) vec3 camera_front;
				alignas(16) vec3 environment_color;
				uint32_t frame_seed;
			} environment_push = {};

			environment_push.inv_view_proj_col2 = context.get_render_parameters().inv_view_projection[2];
			environment_push.camera_pos = context.get_render_parameters().camera_position;
			environment_push.camera_front = context.get_render_parameters().camera_front;
			environment_push.environment_color = vec3(8, 9, 10);
			environment_push.frame_seed = seed.fetch_add(1, std::memory_order_relaxed);
			cmd.push_constants(&environment_push, 0, sizeof(environment_push));

			// Testing only for now.
			GRANITE_MATERIAL_MANAGER()->set_bindless(cmd, 1);
			cmd.set_rtas(2, 0, *tlas);
			cmd.set_sampler(2, 1, StockSampler::LinearWrap);
			cmd.set_sampler(2, 2, StockSampler::LinearClamp);

			auto *indirect = cmd.get_device().get_resource_manager().get_indirect_buffer();
			auto *index = cmd.get_device().get_resource_manager().get_index_buffer();
			auto *attribute = cmd.get_device().get_resource_manager().get_attribute_buffer();

			if (indirect && index && attribute)
			{
				cmd.set_storage_buffer(3, 4, *indirect);
				cmd.set_storage_buffer(3, 5, *index);
				cmd.set_storage_buffer(3, 6, *attribute);

				cmd.set_program("builtin://shaders/lights/directional.vert",
								"builtin://shaders/lights/rt_environment.frag");

				CommandBufferUtil::draw_fullscreen_quad(cmd);
			}
		}
	}
}

void ShaderSuiteResolver::init_shader_suite(Device &device, ShaderSuite &suite,
                                            RendererType renderer,
                                            RenderableType drawable) const
{
	if (drawable == RenderableType::Meshlet &&
	    (renderer == RendererType::GeneralDeferred || renderer == RendererType::GeneralForward ||
	     renderer == RendererType::DepthOnly || renderer == RendererType::MotionVector))
	{
		switch (device.get_resource_manager().get_mesh_encoding())
		{
		case ResourceManager::MeshEncoding::Classic:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/meshlet_classic.vert",
			                    "builtin://shaders/meshlet.frag");
			break;
		case ResourceManager::MeshEncoding::VBOAndIBOMDI:
			if (renderer == RendererType::MotionVector)
			{
				suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/meshlet_mdi_mv.vert",
				                    "builtin://shaders/static_mesh_mv.frag");
			}
			else
			{
				suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/meshlet_mdi.vert",
				                    "builtin://shaders/meshlet.frag");
			}
			break;
		case ResourceManager::MeshEncoding::MeshletDecoded:
			if (renderer == RendererType::MotionVector)
			{
				suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/meshlet.task",
				                    "builtin://shaders/meshlet_decoded_mv.mesh",
				                    "builtin://shaders/static_mesh_mv.frag");
			}
			else
			{
				suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/meshlet.task",
				                    "builtin://shaders/meshlet_decoded.mesh", "builtin://shaders/meshlet.frag");
			}
			break;
		case ResourceManager::MeshEncoding::MeshletEncoded:
			if (renderer == RendererType::MotionVector)
			{
				suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/meshlet.task",
				                    "builtin://shaders/meshlet_encoded_mv.mesh",
				                    "builtin://shaders/static_mesh_mv.frag");
			}
			else
			{
				suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/meshlet.task",
				                    "builtin://shaders/meshlet_encoded.mesh", "builtin://shaders/meshlet.frag");
			}
			break;
		}
	}

	if (renderer == RendererType::GeneralDeferred || renderer == RendererType::GeneralForward)
	{
		switch (drawable)
		{
		case RenderableType::LegacyMesh:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/static_mesh.vert", "builtin://shaders/static_mesh.frag");
			break;

		case RenderableType::DebugMesh:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/debug_mesh.vert", "builtin://shaders/debug_mesh.frag");
			break;

		case RenderableType::DebugProbe:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/debug_probe.vert", "builtin://shaders/debug_probe.frag");
			break;

		case RenderableType::Skybox:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/skybox.vert", "builtin://shaders/skybox.frag");
			break;

		case RenderableType::SkyCylinder:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/skycylinder.vert", "builtin://shaders/skycylinder.frag");
			break;

		case RenderableType::Ground:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/ground.vert", "builtin://shaders/ground.frag");
			break;

		case RenderableType::Ocean:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/ocean/ocean.vert", "builtin://shaders/ocean/ocean.frag");
			break;

		default:
			break;
		}
	}
	else if (renderer == RendererType::DepthOnly || renderer == RendererType::MotionVector)
	{
		switch (drawable)
		{
		case RenderableType::LegacyMesh:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/static_mesh.vert",
			                    renderer == RendererType::DepthOnly ?
			                    "builtin://shaders/static_mesh_depth.frag" :
			                    "builtin://shaders/static_mesh_mv.frag");
			break;

		case RenderableType::Ground:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/ground.vert", "builtin://shaders/dummy_depth.frag");
			break;

		case RenderableType::Ocean:
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/ocean/ocean.vert", "builtin://shaders/dummy_depth.frag");
			break;

		default:
			break;
		}
	}
	else if (renderer == RendererType::Flat)
	{
		if (drawable == RenderableType::Sprite)
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/sprite.vert", "builtin://shaders/sprite.frag");
		else if (drawable == RenderableType::LineUI)
			suite.init_graphics(&device.get_shader_manager(), "builtin://shaders/line_ui.vert", "builtin://shaders/debug_mesh.frag");
	}
}

bool FlushParameters::get_is_layered() const
{
	return false;
}

uint32_t FlushParameters::get_layer() const
{
	return 0;
}

MDICall FlushParameters::get_mdi_call(DrawPipeline, bool) const
{
	return {};
}
}
