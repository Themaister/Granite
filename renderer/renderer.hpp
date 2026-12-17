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

#pragma once

#include "application_wsi_events.hpp"
#include "shader_suite.hpp"
#include "renderer_enums.hpp"

namespace Granite
{
struct Sprite;
class LightClusterer;
class RenderQueue;
struct LightingParameters;
class Frustum;
class RenderGraph;
class Scene;

struct MDICall
{
	const Vulkan::Buffer *indirect_buffer;
	VkDeviceSize indirect_offset;
	VkDeviceSize indirect_count_offset;
	uint32_t indirect_count_max;
};

class ShaderSuiteResolver
{
public:
	virtual ~ShaderSuiteResolver() = default;
	virtual void init_shader_suite(Vulkan::Device &device, ShaderSuite &suite,
	                               RendererType renderer, RenderableType drawable) const;
};

struct FlushParameters
{
	virtual ~FlushParameters() = default;
	virtual uint32_t get_layer() const;
	virtual bool get_is_layered() const;
	virtual MDICall get_mdi_call(DrawPipeline pipe, bool skinned) const;
};

class RenderContextParameterBinder
{
public:
	virtual ~RenderContextParameterBinder() = default;
	virtual void bind_render_context_parameters(Vulkan::CommandBuffer &cmd, const RenderContext &context,
	                                            const FlushParameters *params) = 0;
};

class Renderer : public EventHandler, public Util::IntrusivePtrEnabled<Renderer>
{
public:
	explicit Renderer(RendererType type, const ShaderSuiteResolver *resolver);
	virtual ~Renderer() = default;

	enum RendererOptionBits
	{
		SHADOW_ENABLE_BIT = 1 << 0,
		SHADOW_CASCADE_ENABLE_BIT = 1 << 1,
		FOG_ENABLE_BIT = 1 << 2,
		VOLUMETRIC_DIFFUSE_ENABLE_BIT = 1 << 3,
		POSITIONAL_LIGHT_ENABLE_BIT = 1 << 5,
		POSITIONAL_LIGHT_SHADOW_ENABLE_BIT = 1 << 6,
		SHADOW_VSM_BIT = 1 << 7,
		POSITIONAL_LIGHT_SHADOW_VSM_BIT = 1 << 8,
		SHADOW_PCF_KERNEL_WIDE_BIT = 1 << 9,
		VOLUMETRIC_FOG_ENABLE_BIT = 1 << 10,
		ALPHA_TEST_DISABLE_BIT = 1 << 11,
		AMBIENT_OCCLUSION_BIT = 1 << 14,
		POSITIONAL_DECALS_BIT = 1 << 15
	};
	using RendererOptionFlags = uint32_t;

	enum RendererFlushBits
	{
		FRONT_FACE_CLOCKWISE_BIT = 1 << 0,
		DEPTH_BIAS_BIT = 1 << 1,
		DEPTH_STENCIL_READ_ONLY_BIT = 1 << 2,
		NO_COLOR_BIT = 1 << 3,
		MESH_ASSET_OPAQUE_BIT = 1 << 4,
		MESH_ASSET_TRANSPARENT_BIT = 1 << 5,
		SKIP_SORTING_BIT = 1 << 6,
		DEPTH_TEST_EQUAL_BIT = 1 << 7,
		MESH_ASSET_PHASE_1_BIT = 1 << 8,
		MESH_ASSET_PHASE_2_BIT = 1 << 9,
		MESH_ASSET_FORCE_ALL_VISIBLE_BIT = 1 << 10,
		MESH_ASSET_IGNORE_ALPHA_TEST_BIT = 1 << 11,
		MESH_ASSET_MOTION_VECTOR_BIT = 1 << 12,
		DEPTH_BIAS_MINIMAL_BIT = 1 << 13,
	};
	using RendererFlushFlags = uint32_t;

	void set_mesh_renderer_options(RendererOptionFlags flags);
	void set_mesh_renderer_options_from_lighting(const LightingParameters &params);

	static RendererOptionFlags get_mesh_renderer_options_from_lighting(const LightingParameters &params);
	static std::vector<std::pair<std::string, int>> build_defines_from_renderer_options(
			RendererType type, RendererOptionFlags flags);
	static void bind_global_parameters(Vulkan::CommandBuffer &cmd, const RenderContext &context);
	static void bind_lighting_parameters(Vulkan::CommandBuffer &cmd, const RenderContext &context);
	static void bind_scene_transform_parameters(Vulkan::CommandBuffer &cmd, const RenderContext &context);

	static void bind_meshlet_culling_ubo(
		Vulkan::CommandBuffer &cmd,
		unsigned desc_set, unsigned binding,
		const RenderContext &context,
		const VkViewport &viewport,
		bool cw);

	RendererOptionFlags get_mesh_renderer_options() const;

	void render_debug_aabb(RenderQueue &queue, const RenderContext &context, const AABB &aabb, const vec4 &color);
	void render_debug_frustum(RenderQueue &queue, const RenderContext &context, const Frustum &frustum, const vec4 &color);

	void begin(RenderQueue &queue) const;

	void flush(Vulkan::CommandBuffer &cmd, RenderQueue &queue, const RenderContext &context,
	           RendererFlushFlags options = 0, const FlushParameters *params = nullptr) const;
	// If queue is const, SKIP_SORTING must be set in options.
	void flush(Vulkan::CommandBuffer &cmd, const RenderQueue &queue, const RenderContext &context,
	           RendererFlushFlags options = 0, const FlushParameters *params = nullptr) const;
	// Multi-threaded dispatch from a queue.
	// queue is assumed to be sorted already.
	void flush_subset(Vulkan::CommandBuffer &cmd, const RenderQueue &queue, const RenderContext &context,
	                  RendererFlushFlags options, const FlushParameters *params, unsigned index, unsigned num_indices) const;

	RendererType get_renderer_type() const
	{
		return type;
	}

	void set_render_context_parameter_binder(RenderContextParameterBinder *binder);

	void promote_read_write_cache_to_read_only();

	ShaderSuite *get_shader_suites();

protected:
	mutable ShaderSuite suite[Util::ecast(RenderableType::Count)];

private:
	void on_pipeline_created(const Vulkan::DevicePipelineReadyEvent &e);
	void on_pipeline_destroyed(const Vulkan::DevicePipelineReadyEvent &e);

	Vulkan::Device *device = nullptr;

	DebugMeshInstanceInfo &render_debug(RenderQueue &queue, const RenderContext &context, unsigned count);
	void setup_shader_suite(Vulkan::Device &device, RendererType type);

	RendererType type;
	const ShaderSuiteResolver *resolver = nullptr;
	RenderContextParameterBinder *render_context_parameter_binder = nullptr;
	uint32_t renderer_options = ~0u;

	void set_mesh_renderer_options_internal(RendererOptionFlags flags);

	void render_mesh_assets(Vulkan::CommandBuffer &cmd, const RenderContext &context,
	                        DrawPipeline pipe, const FlushParameters *params,
	                        RendererFlushFlags options, bool skinned) const;
};
using RendererHandle = Util::IntrusivePtr<Renderer>;

class RendererSuite
{
public:
	enum class Type
	{
		ForwardOpaque = 0,
		ForwardTransparent,
		ShadowDepthDirectionalPCF,
		ShadowDepthDirectionalFallbackPCF,
		ShadowDepthPositionalPCF,
		ShadowDepthDirectionalVSM,
		ShadowDepthPositionalVSM,
		PrepassDepth,
		MotionVector,
		Deferred,
		Count
	};

	enum { CacheVersion = 3 };

	void set_renderer(Type type, RendererHandle handle);
	void set_default_renderers();

	struct Config
	{
		bool pcf_wide = false;
		bool directional_light_vsm = false;
		bool forward_z_prepass = false;
		bool cascaded_directional_shadows = false;
	};

	void update_mesh_rendering_options(const RenderContext &context, const Config &config);

	Renderer &get_renderer(Type type);
	const Renderer &get_renderer(Type type) const;
	void promote_read_write_cache_to_read_only();

	void register_variants_from_cache();
	bool load_variant_cache(const std::string &path);
	bool save_variant_cache(const std::string &path);

private:
	RendererHandle handles[Util::ecast(Type::Count)];

	struct Variant
	{
		Type renderer_suite_type;
		RenderableType renderable_type;
		VariantSignatureKey key;
	};
	std::vector<Variant> variants;
	Util::Hash current_config_hash = 0;
};

class DeferredLightRenderer
{
public:
	static void render_light(Vulkan::CommandBuffer &cmd, const RenderContext &context, Renderer::RendererOptionFlags flags);
};

class SoftRTLightingRenderer
{
public:
	static void add_directional_shadows_pass_rt(RenderGraph &graph, Scene &scene, RenderContext &context,
	                                            const std::string &output,
	                                            const std::string &depth, const std::string &normal,
	                                            const std::string &mv);

	static void add_ambient_occlusion_pass_rt(RenderGraph &graph, Scene &scene, RenderContext &context,
	                                          const std::string &output,
	                                          const std::string &depth, const std::string &normal,
	                                          const std::string &mv);

	static void add_environment_hemisphere_restir_pass(RenderGraph &graph, Scene &scene, RenderContext &context,
	                                                   const std::string &tag,
	                                                   const std::string &output_diffuse,
	                                                   const std::string &output_specular,
	                                                   const std::string &depth,
	                                                   const std::string &base_color,
	                                                   const std::string &normal,
	                                                   const std::string &pbr,
	                                                   const std::string &mv);

	static void add_environment_hemisphere_sample_pass(RenderGraph &graph, Scene &scene, RenderContext &context,
	                                                   const std::string &tag,
	                                                   const std::string &output_diffuse,
	                                                   const std::string &output_specular,
	                                                   const std::string &depth,
	                                                   const std::string &base_color,
	                                                   const std::string &normal,
	                                                   const std::string &pbr,
	                                                   const std::string &mv);

	static void add_environment_indirect_sample_pass(RenderGraph &graph, Scene &scene, RenderContext &context,
	                                                 const std::string &tag,
	                                                 const std::string &output_diffuse,
	                                                 const std::string &output_specular,
	                                                 const std::string &depth,
	                                                 const std::string &base_color,
	                                                 const std::string &normal,
	                                                 const std::string &pbr,
	                                                 const std::string &mv);

private:

	static void render_directional_shadows_rt(Vulkan::CommandBuffer &cmd, const RenderContext &context,
	                                          const Vulkan::Buffer &output, const Vulkan::ImageView &depth, uint32_t seed);

	static void render_ambient_occlusion_rt(Vulkan::CommandBuffer &cmd, const RenderContext &context,
	                                        const Vulkan::Buffer &output, const Vulkan::ImageView &depth,
	                                        const Vulkan::ImageView &normal, uint32_t seed);

	static void add_binary_denoiser_passes(RenderGraph &graph, RenderContext &context,
	                                       const std::string &tag,
	                                       const std::string &output,
	                                       const std::string &binary_result_buffer,
	                                       const std::string &depth, const std::string &normal,
	                                       const std::string &mv);

	static void add_svgf_denoiser_passes(RenderGraph &graph, RenderContext &context,
	                                     const std::string &tag,
	                                     const std::string &output,
	                                     const std::string &input,
	                                     const std::string &depth, const std::string &normal,
	                                     const std::string &mv);

	struct TileClassificationResources
	{
		const Vulkan::ImageView *depth;
		const Vulkan::ImageView *mv;
		const Vulkan::ImageView *normal;
		const Vulkan::ImageView *history;
		const Vulkan::ImageView *depth_history;
		const Vulkan::Buffer *raw_trace_buffer;
		const Vulkan::Buffer *tile_metadata;
		const Vulkan::ImageView *reprojection_results;
		const Vulkan::ImageView *moments_history;
		const Vulkan::ImageView *moments;
	};

	static void tile_classification_directional_shadows_rt(
		Vulkan::CommandBuffer &cmd, const RenderContext &context,
		const TileClassificationResources &resources);

	struct FilterResources
	{
		const Vulkan::ImageView *depth;
		const Vulkan::ImageView *normal;
		const Vulkan::Buffer *tile_metadata;
		const Vulkan::ImageView *scratch0;
		const Vulkan::ImageView *scratch1;
		const Vulkan::ImageView *scratch2;
		const Vulkan::ImageView *output;
	};

	static void filter_soft_shadows_rt(
		Vulkan::CommandBuffer &cmd, const RenderContext &context,
		const FilterResources &resources);
};
}
