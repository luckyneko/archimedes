/*
 *  Created by LuckyNeko on 24/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#pragma once

#include "archimedes/acmDeviceInfo.h"
#include "archimedes/acmError.h"
#include "archimedes/acmForward.h"
#include "archimedes/acmTypes.h"
#include "archimedes/DeferredDestroyQueue.h"
#include "archimedes/ResourcePool.h"
#include "archimedes/vulkan/Memory.h"
#include "archimedes/vulkan/Resources.h"

#include <vulkan/vulkan.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace acm::vulkan
{
	// One acquired swapchain frame for Device::submitFrame. Without a command buffer,
	// renderFinished or swapChain nothing is presented: the batch only consumes the
	// acquire semaphore and signals the fence.
	struct FrameSubmission
	{
		VkCommandBuffer commandBuffer{VK_NULL_HANDLE};
		VkSemaphore imageAvailable{VK_NULL_HANDLE};
		VkSemaphore renderFinished{VK_NULL_HANDLE};
		VkFence inFlight{VK_NULL_HANDLE};
		VkSwapchainKHR swapChain{VK_NULL_HANDLE};
		uint32_t imageIndex{0};
	};

	// What Device::submitFrame left behind, error or not: whether a batch that signals the
	// fence is pending (and its serial), and whether the swapchain must be rebuilt.
	struct FrameSubmitResult
	{
		bool submitted{false};
		bool commandsSubmitted{false}; // whether that was the frame's own commands, not an empty submission
		uint64_t serial{0};
		bool needsRecreate{false};
	};

	// Move-only logical-device backend. Owns every device-scoped resource pool,
	// the queue submission path, deferred destruction, and the memory allocator.
	class Device
	{
	public:
		// Lifetime
		Device(acm::vulkan::Instance& instance, const acm::DeviceInfo& deviceInfo, uint32_t queueFamily, const acm::DeviceConfig& config);
		~Device();

		// State
		bool valid() const { return m_device != VK_NULL_HANDLE; }
		acm::Error error() const { return m_error; }

		// Capabilities
		const acm::DeviceInfo& deviceInfo() const { return m_deviceInfo; }
		acm::vulkan::Instance& instance() const { return *m_instance; }
		uint32_t queueFamily() const { return m_queueFamily; }
		const acm::DeviceFeatures& enabledFeatures() const { return m_enabledFeatures; }
		const VkPhysicalDeviceProperties& properties() const { return m_properties.properties; }
		VkSampleCountFlagBits sampleCount(acm::SampleCount requested) const;
		acm::SampleCount maxSampleCount() const;
		size_t minUniformBufferOffsetAlignment() const;
		// The one push-constant range every pipeline layout of this device declares: all the
		// stages a pipeline here can have, from offset 0, as many bytes as the device holds.
		// Layouts with identical ranges stay compatible, so a bound descriptor set and the
		// pushed bytes carry from one pipeline to the next whatever each declared it reads.
		VkPushConstantRange pushConstantRange() const;

		size_t memoryBlockCount() const { return m_allocator->blockCount(); }

		// Messages
		// One of the library's own warnings, delivered to the owning instance's log handler:
		// a request that was degraded or ignored. The parts are streamed into one line, so a
		// float reads as a caller wrote it ("lineWidth ", 2.0f gives "lineWidth 2"). Name the
		// object, what was asked and what is used instead.
		template <typename... Parts>
		void warn(const Parts&... parts) const
		{
			std::ostringstream text;
			(text << ... << parts);
			warnText(text.str());
		}

		// Synchronization
		// Waits the device idle under the queue mutex, then collects garbage up to the last
		// serial submitted before the wait and returns that serial. Other threads may keep
		// submitting once the wait returns, so later collection must not go past it.
		uint64_t waitIdle();
		// The wait alone. What a payload destructor that needs an idle device calls, since it
		// may be running inside a collection, which must not start another.
		uint64_t waitWithoutCollecting();
		// Destroys what was released before a submission up to `completedSerial`, and what that
		// lets go of in turn, to the end of the chain, unless something was submitted since: a
		// resource waits for every submission made before its own last release. Never call with
		// the queue mutex held: payload destructors run here, and some of them (a SwapChain's)
		// wait the device idle.
		void collectGarbage(uint64_t completedSerial);

		// Native access
		VkDevice vkDevice() const { return m_device; }
		VkPhysicalDevice vkPhysicalDevice() const { return m_physicalDevice; }
		VkQueue vkQueue() const { return m_queue; }
		acm::vulkan::MemoryAllocator& allocator() const { return *m_allocator; }
		acm::Error withQueue(const std::function<void(VkQueue)>& work);

		// Submission
		acm::Error copyBuffer(VkBuffer source, VkBuffer destination, VkDeviceSize size);
		acm::Error submitOneShot(const std::function<void(VkCommandBuffer)>& record);
		// Resets the fence, submits and presents. If the frame cannot be submitted it still
		// tries to consume the acquire semaphore and signal the fence; `result` says what
		// is pending either way.
		acm::Error submitFrame(const acm::vulkan::FrameSubmission& frame, acm::vulkan::FrameSubmitResult& result);

		// Factories
		acm::Buffer createBuffer(size_t size, acm::BufferUsage usage);
		acm::Texture createTexture(acm::Format format, acm::Extent2D extent, const acm::TextureConfig& config);
		acm::Sampler createSampler(float maxAnisotropy);
		acm::Shader createShader(const std::vector<char>& spirv);
		acm::DescriptorSetLayout createDescriptorSetLayout(const std::vector<acm::DescriptorBinding>& bindings);
		acm::DescriptorSet createDescriptorSet(const acm::DescriptorSetLayout& layout);
		acm::Pipeline createPipeline(const acm::PipelineShaders& shaders, const acm::RenderTarget& target, const acm::PipelineConfig& config);
		acm::ComputePipeline createComputePipeline(const acm::Shader& compute, const acm::DescriptorSetLayout& layout, const acm::ComputePipelineConfig& config);
		acm::RenderTarget createRenderTarget(VkImage image, acm::Format format, acm::Extent2D extent, bool depth, acm::SampleCount samples);
		acm::RenderTarget createRenderTarget(const acm::Texture& texture, const acm::RenderTargetConfig& config);
		// Ends a swapchain image's target before its swapchain is destroyed, once the device
		// has finished with it: the view of the borrowed image is destroyed now and every
		// copied wrapper goes stale; the rest of the payload leaves through deferred collection.
		void retireSwapChainTarget(acm::RenderTarget& target);
		acm::SwapChain createSwapChain(const acm::Surface& surface, acm::SurfaceFormat format, acm::PresentMode presentMode, const acm::SwapChainConfig& config);
		acm::CommandPool createCommandPool();
		acm::CommandBuffer allocateCommandBuffer(const acm::CommandPool& pool);
		acm::Error submitCommandBufferSync(const acm::CommandBuffer& commandBuffer);
		acm::Renderer createRenderer(const acm::SwapChain& swapChain);

	private:
		// Internals
		static const char* missingRequiredFeature(const acm::DeviceFeatures& available, const acm::DeviceFeatures& required);
		static acm::DeviceFeatures requestedFeatures(const acm::DeviceFeatures& available, const acm::DeviceConfig& config);
		static acm::Error constructionError(acm::Error error, const char* fallback);
		void warnText(const std::string& text) const;
		VkResult queueSubmit(VkCommandBuffer commandBuffer, const VkSemaphoreSubmitInfo* waitSemaphore, const VkSemaphoreSubmitInfo* signalSemaphore, VkFence fence, uint64_t& submittedSerial);
		template <typename T, typename Constructor>
		auto emplaceResource(acm::ResourcePool<T>& pool, Constructor&& construct)
		{
			return pool.emplace(std::forward<Constructor>(construct));
		}
		template <typename T>
		void clearResourcePool(acm::ResourcePool<T>& pool)
		{
			pool.clear([this](T&& resource)
					   { m_deferredDestroy.enqueue(m_lastSubmittedSerial.load(std::memory_order_relaxed), std::move(resource)); });
		}
		template <typename T>
		void collectResourcePool(acm::ResourcePool<T>& pool, uint64_t completedSerial)
		{
			bool swept = false;
			pool.collectGarbage([this, &swept](T&& resource)
								{
									m_deferredDestroy.enqueue(m_lastSubmittedSerial.load(std::memory_order_relaxed), std::move(resource));
									swept = true; });
			if (swept)
				m_deferredDestroy.collect(completedSerial);
		}

		acm::vulkan::Instance* m_instance{nullptr};
		acm::DeviceInfo m_deviceInfo;
		uint32_t m_queueFamily{0};
		acm::DeviceFeatures m_enabledFeatures;
		VkPhysicalDevice m_physicalDevice{VK_NULL_HANDLE};
		VkPhysicalDeviceProperties2 m_properties{};
		VkDevice m_device{VK_NULL_HANDLE};
		VkQueue m_queue{VK_NULL_HANDLE};
		std::unique_ptr<acm::vulkan::MemoryAllocator> m_allocator;
		std::mutex m_queueMutex;
		std::atomic<uint64_t> m_lastSubmittedSerial{0};
		acm::DeferredDestroyQueue m_deferredDestroy;
		acm::ResourcePool<acm::vulkan::Buffer> m_buffers;
		acm::ResourcePool<acm::vulkan::Texture> m_textures;
		acm::ResourcePool<acm::vulkan::Sampler> m_samplers;
		acm::ResourcePool<acm::vulkan::Shader> m_shaders;
		acm::ResourcePool<acm::vulkan::DescriptorSetLayout> m_descriptorSetLayouts;
		acm::ResourcePool<acm::vulkan::DescriptorSet> m_descriptorSets;
		acm::ResourcePool<acm::vulkan::Pipeline> m_pipelines;
		acm::ResourcePool<acm::vulkan::ComputePipeline> m_computePipelines;
		acm::ResourcePool<acm::vulkan::RenderTarget> m_renderTargets;
		acm::ResourcePool<acm::vulkan::SwapChain> m_swapChains;
		acm::ResourcePool<acm::vulkan::CommandPool> m_commandPools;
		acm::ResourcePool<acm::vulkan::CommandBuffer> m_commandBuffers;
		acm::ResourcePool<acm::vulkan::Renderer> m_renderers;
		acm::Error m_error;
	};
} // namespace acm::vulkan
