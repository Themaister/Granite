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

#include "abstract_renderable.hpp"

#include "command_buffer.hpp"
#include "enum_cast.hpp"
#include "hash.hpp"
#include "intrusive_hash_map.hpp"
#include "math.hpp"
#include "radix_sorter.hpp"
#include <list>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace Vulkan
{
class Device;
class ResourceManager;
}

namespace Granite
{
class ShaderSuite;
class RenderContext;
class AbstractRenderable;
class PositionalLight;
struct VolumetricDiffuseLightComponent;
struct VolumetricFogRegionComponent;
struct VolumetricDecalComponent;
struct RenderInfoComponent;

struct RenderableInfo
{
	const AbstractRenderable *renderable;
	const RenderInfoComponent *transform;
	Util::Hash transform_hash;
};

struct PositionalLightInfo
{
	PositionalLight *light;
	const RenderInfoComponent *transform;
	Util::Hash transform_hash;
};
using VisibilityList = std::vector<RenderableInfo>;
using PositionalLightList = std::vector<PositionalLightInfo>;

struct VolumetricDiffuseLightInfo
{
	VolumetricDiffuseLightComponent *light;
	const RenderInfoComponent *transform;
};
using VolumetricDiffuseLightList = std::vector<VolumetricDiffuseLightInfo>;

struct VolumetricFogRegionInfo
{
	VolumetricFogRegionComponent *region;
	const RenderInfoComponent *transform;
};
using VolumetricFogRegionList = std::vector<VolumetricFogRegionInfo>;

struct VolumetricDecalInfo
{
	VolumetricDecalComponent *decal;
	const RenderInfoComponent *transform;
};
using VolumetricDecalList = std::vector<VolumetricDecalInfo>;

enum class Queue : unsigned
{
	Opaque = 0,
	Transparent,
	Count
};

enum class StaticLayer : unsigned
{
	Front,
	Default,
	Back,
	Last,
	Count
};

struct RenderInfo
{
	static uint64_t get_sort_key(const RenderContext &context, Queue queue_type,
	                             Util::Hash pipeline_hash, Util::Hash draw_hash,
	                             const vec3 &center,
	                             StaticLayer layer = StaticLayer::Default);
	static uint64_t get_sprite_sort_key(Queue queue_type,
	                                    Util::Hash pipeline_hash, Util::Hash draw_hash,
	                                    float layer, StaticLayer static_layer = StaticLayer::Default);
	static uint64_t get_background_sort_key(Queue queue_type, Util::Hash pipeline_hash, Util::Hash draw_hash);

private:
	RenderInfo() = default;
};

struct RenderQueueData;
using RenderFunc = void (*)(Vulkan::CommandBuffer &, const RenderQueueData *, unsigned);

struct RenderQueueData
{
	// How to render an object.
	RenderFunc render;

	// Per-draw call specific data. Understood by the render callback.
	const void *render_info;

	// Per-instance specific data. Understood by the render callback.
	const void *instance_data;

	// Sorting key.
	// Lower sorting keys will appear earlier.
	uint64_t sorting_key;
};

struct QueueDataWrappedErased : Util::IntrusiveHashMapEnabled<QueueDataWrappedErased>
{
};

template <typename T>
struct QueueDataWrapped : QueueDataWrappedErased
{
	T data;
};

// The fixed function optimized path.
struct MeshAssetDrawTaskInfo
{
	uint32_t aabb_instance; // Index to AABB for culling.
	uint32_t occluder_state_offset; // Base index to occlusion states.
	uint32_t node_instance; // Base index to transform node.
	uint32_t mesh_index_count; // Packed meshlet index (upper 27 bits), and count - 1 (lower 5 bits).
	uint32_t material_flags;
};

enum
{
	MESH_ASSET_MATERIAL_TEXTURE_INDEX_OFFSET = 0,
	MESH_ASSET_MATERIAL_TEXTURE_INDEX_BITS = 12,
	MESH_ASSET_MATERIAL_PAYLOAD_OFFSET = 12, // This is currently unused.
	MESH_ASSET_MATERIAL_PAYLOAD_BITS = 6,
	MESH_ASSET_MATERIAL_UV_CLAMP_OFFSET = 18,
	MESH_ASSET_MATERIAL_TEXTURE_MASK_OFFSET = 19,
	// Needs to fit in 24-bit so we can encode this in a TLAS instance cleanly.
};

struct MeshletViewportUBO
{
	vec4 viewport;
	vec4 planes[6];
	mat4 view;
	vec4 viewport_scale_bias;
	uvec2 hiz_resolution;
	float winding;
	uint32_t hiz_min_lod;
	uint32_t hiz_max_lod;
};

static_assert(sizeof(MeshAssetDrawTaskInfo) == 20, "Expected MeshAssetDrawInfo to be 20 bytes.");

class MeshAssetRenderable;

class RenderQueue
{
public:
	enum { BlockSize = 64 * 1024 };

	RenderQueue() = default;
	void operator=(const RenderQueue &) = delete;
	RenderQueue(const RenderQueue &) = delete;
	~RenderQueue();

	template <typename T>
	T *push(Queue queue, Util::Hash instance_key, uint64_t sorting_key,
	        RenderFunc render, void *instance_data)
	{
		static_assert(std::is_trivially_destructible<T>::value, "Dispatchable type is not trivially destructible!");

		assert(instance_key != 0);
		assert(sorting_key != 0);

		Util::Hasher h(instance_key);
		h.pointer(render);

		using WrappedT = QueueDataWrapped<T>;

		auto *itr = render_infos.find(h.get());
		if (itr)
		{
			auto *t = static_cast<WrappedT *>(itr);
			enqueue_queue_data(queue, { render, &t->data, instance_data, sorting_key });
			return nullptr;
		}
		else
		{
			void *buffer = allocate(sizeof(WrappedT), alignof(WrappedT));
			if (!buffer)
				throw std::bad_alloc();

			auto *t = new(buffer) WrappedT();
			t->set_hash(h.get());
			render_infos.insert_replace(t);
			enqueue_queue_data(queue, { render, &t->data, instance_data, sorting_key });
			return &t->data;
		}
	}

	void *allocate(size_t size, size_t alignment = 64);

	template <typename T>
	T *allocate_one()
	{
		static_assert(std::is_trivially_destructible<T>::value, "Type is not trivially destructible!");
		auto *t = static_cast<T *>(allocate(sizeof(T), alignof(T)));
		if (t)
			new (t) T();
		return t;
	}

	template <typename T>
	T *allocate_many(size_t n)
	{
		static_assert(std::is_trivially_destructible<T>::value, "Type is not trivially destructible!");
		auto *t = static_cast<T *>(allocate(sizeof(T) * n, alignof(T)));
		if (t)
			for (size_t i = 0; i < n; i++)
				new (&t[i]) T();
		return t;
	}

	void combine_render_info(const RenderQueue &queue);
	void reset();

	struct RenderQueueDataVector
	{
		Util::SmallVector<RenderQueueData, 64> raw_input;
		Util::DynamicArray<RenderQueueData> sorted_output;
		Util::RadixSorter<uint64_t, 8, 8, 8, 8, 8, 8, 8, 8> sorter;
		size_t size() const { return raw_input.size(); }
		void clear()
		{
			raw_input.clear();
			sorter.resize(0);
		}
		const RenderQueueData *sorted_data() const { return sorted_output.data(); }
	};

	const RenderQueueDataVector &get_queue_data(Queue queue) const
	{
		return queues[Util::ecast(queue)];
	}

	// Only considers generic drawables. MeshAssetDrawTaskInfo is supposed to be handled specially
	// through SceneTransformManager.
	void sort();
	void dispatch(Queue queue, Vulkan::CommandBuffer &cmd, const Vulkan::CommandBufferSavedState *state) const;
	void dispatch_range(Queue queue, Vulkan::CommandBuffer &cmd, const Vulkan::CommandBufferSavedState *state, size_t begin, size_t end) const;
	void dispatch_subset(Queue queue, Vulkan::CommandBuffer &cmd, const Vulkan::CommandBufferSavedState *state, unsigned index, unsigned num_indices) const;
	size_t get_dispatch_size(Queue queue) const;

	void set_shader_suites(ShaderSuite *suite)
	{
		shader_suites = suite;
	}

	ShaderSuite *get_shader_suites() const
	{
		return shader_suites;
	}

	void push_renderables(const RenderContext &context, const RenderableInfo *visible, size_t count);
	void push_depth_renderables(const RenderContext &context, const RenderableInfo *visible, size_t count);
	void push_motion_vector_renderables(const RenderContext &context, const RenderableInfo *visible, size_t count);

	void set_device(Vulkan::Device *device);

	Vulkan::ResourceManager &get_resource_manager()
	{
		VK_ASSERT(resource_manager);
		return *resource_manager;
	}

private:
	Vulkan::ResourceManager *resource_manager = nullptr;
	void enqueue_queue_data(Queue queue, const RenderQueueData &data);

	struct Block : Util::IntrusivePtrEnabled<Block>
	{
		std::unique_ptr<uint8_t[]> large_buffer;
		uintptr_t ptr = 0;
		uintptr_t begin = 0;
		uintptr_t end = 0;
		uint8_t inline_buffer[BlockSize];

		explicit Block(size_t size)
		{
			large_buffer.reset(new uint8_t[size]);
			begin = reinterpret_cast<uintptr_t>(large_buffer.get());
			end = reinterpret_cast<uintptr_t>(large_buffer.get()) + size;
			reset();
		}

		Block()
		{
			begin = reinterpret_cast<uintptr_t>(inline_buffer);
			end = reinterpret_cast<uintptr_t>(inline_buffer) + BlockSize;
			reset();
		}

		void operator=(const Block &) = delete;
		Block(const Block &) = delete;

		void reset()
		{
			ptr = begin;
		}
	};

	static Util::ThreadSafeObjectPool<Block> allocator_pool;

	static void *allocate_from_block(Block &block, size_t size, size_t alignment);
	Block *insert_block();
	Block *insert_large_block(size_t size, size_t alignment);

	RenderQueueDataVector queues[Util::ecast(Queue::Count)];
	Util::SmallVector<Block *, 64> blocks;
	Block *current = nullptr;

	ShaderSuite *shader_suites = nullptr;
	Util::IntrusiveHashMapHolder<QueueDataWrappedErased> render_infos;
	void recycle_blocks();
};
}
