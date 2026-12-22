/*
 *  Created by LuckyNeko on 24/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#include "archimedes/vulkan/Device.h"

#include "archimedes/acmBuffer.h"
#include "archimedes/acmCommandBuffer.h"
#include "archimedes/acmCommandPool.h"
#include "archimedes/acmComputePipeline.h"
#include "archimedes/acmDescriptorSet.h"
#include "archimedes/acmDescriptorSetLayout.h"
#include "archimedes/acmPipeline.h"
#include "archimedes/acmRenderer.h"
#include "archimedes/acmRenderTarget.h"
#include "archimedes/acmSampler.h"
#include "archimedes/acmShader.h"
#include "archimedes/acmSurface.h"
#include "archimedes/acmSwapChain.h"
#include "archimedes/acmTexture.h"
#include "archimedes/vulkan/Convert.h"
#include "archimedes/vulkan/Instance.h"

#include <cstring>
#include <string>
#include <utility>

namespace acm::vulkan
{

	// -----------------------------------------------------------------------------
	// Lifetime
	// -----------------------------------------------------------------------------

	Device::Device(Instance& instance, const acm::DeviceInfo& deviceInfo, uint32_t queueFamily, const acm::DeviceConfig& config)
		: m_instance(&instance)
	{
		if (!m_instance || !m_instance->valid() || deviceInfo.index >= m_instance->devices().size())
		{
			m_error = acm::Error("failed to create device from invalid instance or DeviceInfo");
			return;
		}
		m_deviceInfo = m_instance->devices()[deviceInfo.index];
		m_physicalDevice = m_instance->physicalDevice(deviceInfo.index);
		if (!m_physicalDevice || queueFamily >= m_deviceInfo.queues.size())
		{
			m_error = acm::Error("failed to create device from invalid queue family");
			return;
		}
		m_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		vkGetPhysicalDeviceProperties2(m_physicalDevice, &m_properties);
		if (const char* missing = missingRequiredFeature(m_deviceInfo.features, config.requiredFeatures))
		{
			m_error = acm::Error(std::string("failed to create device: required feature ") + missing + " is unavailable");
			return;
		}
		m_enabledFeatures = requestedFeatures(m_deviceInfo.features, config);

		float queuePriority = 1.0f;
		VkDeviceQueueCreateInfo queueCreateInfo = {};
		queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		queueCreateInfo.queueFamilyIndex = queueFamily;
		queueCreateInfo.queueCount = 1;
		queueCreateInfo.pQueuePriorities = &queuePriority;

		std::vector<const char*> deviceExtensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};

		uint32_t deviceExtensionCount = 0;
		vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &deviceExtensionCount, nullptr);
		std::vector<VkExtensionProperties> availableDeviceExtensions(deviceExtensionCount);
		vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &deviceExtensionCount, availableDeviceExtensions.data());
		for (const auto& extension : availableDeviceExtensions)
		{
			if (std::strcmp(extension.extensionName, "VK_KHR_portability_subset") == 0)
			{
				deviceExtensions.push_back("VK_KHR_portability_subset");
				break;
			}
		}

		VkPhysicalDeviceVulkan13Features vulkan13Features = {};
		vulkan13Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
		vulkan13Features.synchronization2 = VK_TRUE;
		vulkan13Features.dynamicRendering = VK_TRUE;
		VkPhysicalDeviceFeatures2 deviceFeatures = {};
		deviceFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		deviceFeatures.pNext = &vulkan13Features;
		deviceFeatures.features.fillModeNonSolid = m_enabledFeatures.fillModeNonSolid ? VK_TRUE : VK_FALSE;
		deviceFeatures.features.wideLines = m_enabledFeatures.wideLines ? VK_TRUE : VK_FALSE;
		deviceFeatures.features.samplerAnisotropy = m_enabledFeatures.samplerAnisotropy ? VK_TRUE : VK_FALSE;
		deviceFeatures.features.sampleRateShading = m_enabledFeatures.sampleRateShading ? VK_TRUE : VK_FALSE;
		deviceFeatures.features.fragmentStoresAndAtomics = m_enabledFeatures.fragmentStoresAndAtomics ? VK_TRUE : VK_FALSE;

		VkDeviceCreateInfo deviceCreateInfo = {};
		deviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		deviceCreateInfo.pNext = &deviceFeatures;
		deviceCreateInfo.pQueueCreateInfos = &queueCreateInfo;
		deviceCreateInfo.queueCreateInfoCount = 1;
		deviceCreateInfo.enabledExtensionCount = uint32_t(deviceExtensions.size());
		deviceCreateInfo.ppEnabledExtensionNames = deviceExtensions.data();

		if (vkCreateDevice(m_physicalDevice, &deviceCreateInfo, nullptr, &m_device) != VK_SUCCESS)
		{
			m_error = acm::Error("failed to create device");
			return;
		}

		vkGetDeviceQueue(m_device, queueFamily, 0, &m_queue);
		m_queueFamily = queueFamily;
		m_allocator = std::make_unique<MemoryAllocator>(m_device, m_physicalDevice);
	}

	Device::~Device()
	{
		if (!m_device)
			return;

		vkDeviceWaitIdle(m_device);
		clearResourcePool(m_renderers);
		clearResourcePool(m_commandBuffers);
		clearResourcePool(m_commandPools);
		clearResourcePool(m_swapChains);
		clearResourcePool(m_computePipelines);
		clearResourcePool(m_pipelines);
		clearResourcePool(m_descriptorSets);
		clearResourcePool(m_renderTargets);
		clearResourcePool(m_descriptorSetLayouts);
		clearResourcePool(m_shaders);
		clearResourcePool(m_samplers);
		clearResourcePool(m_textures);
		clearResourcePool(m_buffers);
		// Nothing can submit any more, so every pending serial is complete.
		collectGarbage(UINT64_MAX);

		m_allocator.reset();
		vkDestroyDevice(m_device, nullptr);
	}

	// -----------------------------------------------------------------------------
	// Capabilities
	// -----------------------------------------------------------------------------

	const char* Device::missingRequiredFeature(const acm::DeviceFeatures& available, const acm::DeviceFeatures& required)
	{
		if (required.fillModeNonSolid && !available.fillModeNonSolid)
			return "fillModeNonSolid";
		if (required.wideLines && !available.wideLines)
			return "wideLines";
		if (required.samplerAnisotropy && !available.samplerAnisotropy)
			return "samplerAnisotropy";
		if (required.sampleRateShading && !available.sampleRateShading)
			return "sampleRateShading";
		if (required.fragmentStoresAndAtomics && !available.fragmentStoresAndAtomics)
			return "fragmentStoresAndAtomics";
		return nullptr;
	}

	acm::DeviceFeatures Device::requestedFeatures(const acm::DeviceFeatures& available, const acm::DeviceConfig& config)
	{
		acm::DeviceFeatures features;
		features.fillModeNonSolid = available.fillModeNonSolid && (config.requiredFeatures.fillModeNonSolid || config.optionalFeatures.fillModeNonSolid);
		features.wideLines = available.wideLines && (config.requiredFeatures.wideLines || config.optionalFeatures.wideLines);
		features.samplerAnisotropy = available.samplerAnisotropy && (config.requiredFeatures.samplerAnisotropy || config.optionalFeatures.samplerAnisotropy);
		features.sampleRateShading = available.sampleRateShading && (config.requiredFeatures.sampleRateShading || config.optionalFeatures.sampleRateShading);
		features.fragmentStoresAndAtomics = available.fragmentStoresAndAtomics && (config.requiredFeatures.fragmentStoresAndAtomics || config.optionalFeatures.fragmentStoresAndAtomics);
		return features;
	}

	VkSampleCountFlagBits Device::sampleCount(acm::SampleCount requested) const
	{
		const uint32_t wanted = sampleCountValue(requested);
		const VkSampleCountFlags supported = properties().limits.framebufferColorSampleCounts & properties().limits.framebufferDepthSampleCounts;
		for (uint32_t samples = wanted; samples >= 2; samples >>= 1)
			if (supported & samples)
				return VkSampleCountFlagBits(samples);
		return VK_SAMPLE_COUNT_1_BIT;
	}

	acm::SampleCount Device::maxSampleCount() const
	{
		const VkSampleCountFlags supported = properties().limits.framebufferColorSampleCounts & properties().limits.framebufferDepthSampleCounts;
		if (supported & VK_SAMPLE_COUNT_8_BIT)
			return acm::SampleCount::Eight;
		if (supported & VK_SAMPLE_COUNT_4_BIT)
			return acm::SampleCount::Four;
		if (supported & VK_SAMPLE_COUNT_2_BIT)
			return acm::SampleCount::Two;
		return acm::SampleCount::One;
	}

	size_t Device::minUniformBufferOffsetAlignment() const
	{
		return size_t(properties().limits.minUniformBufferOffsetAlignment);
	}

	VkPushConstantRange Device::pushConstantRange() const
	{
		const uint32_t limit = properties().limits.maxPushConstantsSize;
		VkPushConstantRange range = {};
		range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
		range.size = limit - limit % 4; // a range's size is a multiple of 4
		return range;
	}

	// -----------------------------------------------------------------------------
	// Synchronization
	// -----------------------------------------------------------------------------

	uint64_t Device::waitIdle()
	{
		const uint64_t completedSerial = waitWithoutCollecting();
		collectGarbage(completedSerial);
		return completedSerial;
	}

	uint64_t Device::waitWithoutCollecting()
	{
		// vkDeviceWaitIdle needs the queue externally synchronized, and holding the queue
		// mutex pins the serial: nothing submitted after this wait can count as complete.
		std::lock_guard<std::mutex> lock(m_queueMutex);
		vkDeviceWaitIdle(m_device);
		return m_lastSubmittedSerial.load(std::memory_order_relaxed);
	}

	void Device::collectGarbage(uint64_t completedSerial)
	{
		// Owners before what they own, each kind destroyed before the next is swept: what a
		// payload lets go of is always of a kind still to come, so one pass reaches the end of
		// every chain. A new kind goes above every kind it holds. What is let go is tagged when
		// it is swept, like anything a host releases, and not with its owner's serial, since a
		// later submission may have used it too.
		m_deferredDestroy.collect(completedSerial);
		collectResourcePool(m_renderers, completedSerial);
		collectResourcePool(m_commandBuffers, completedSerial);
		collectResourcePool(m_commandPools, completedSerial);
		collectResourcePool(m_swapChains, completedSerial);
		collectResourcePool(m_computePipelines, completedSerial);
		collectResourcePool(m_pipelines, completedSerial);
		collectResourcePool(m_descriptorSets, completedSerial);
		collectResourcePool(m_renderTargets, completedSerial);
		collectResourcePool(m_descriptorSetLayouts, completedSerial);
		collectResourcePool(m_shaders, completedSerial);
		collectResourcePool(m_samplers, completedSerial);
		collectResourcePool(m_textures, completedSerial);
		collectResourcePool(m_buffers, completedSerial);
	}

	// -----------------------------------------------------------------------------
	// Submission
	// -----------------------------------------------------------------------------

	acm::Error Device::copyBuffer(VkBuffer source, VkBuffer destination, VkDeviceSize size)
	{
		return submitOneShot([source, destination, size](VkCommandBuffer commandBuffer)
							 {
			VkBufferCopy region = {};
			region.size = size;
			vkCmdCopyBuffer(commandBuffer, source, destination, 1, &region); });
	}

	acm::Error Device::submitOneShot(const std::function<void(VkCommandBuffer)>& record)
	{
		VkCommandPoolCreateInfo poolInfo = {};
		poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
		poolInfo.queueFamilyIndex = m_queueFamily;
		VkCommandPool pool = VK_NULL_HANDLE;
		if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &pool) != VK_SUCCESS)
			return acm::Error("failed to create one-shot command pool");

		VkCommandBufferAllocateInfo allocationInfo = {};
		allocationInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocationInfo.commandPool = pool;
		allocationInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocationInfo.commandBufferCount = 1;
		VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
		if (vkAllocateCommandBuffers(m_device, &allocationInfo, &commandBuffer) != VK_SUCCESS)
		{
			vkDestroyCommandPool(m_device, pool, nullptr);
			return acm::Error("failed to allocate one-shot command buffer");
		}

		VkCommandBufferBeginInfo beginInfo = {};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		if (vkBeginCommandBuffer(commandBuffer, &beginInfo) != VK_SUCCESS)
		{
			vkDestroyCommandPool(m_device, pool, nullptr);
			return acm::Error("failed to begin one-shot command buffer");
		}
		record(commandBuffer);
		if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS)
		{
			vkDestroyCommandPool(m_device, pool, nullptr);
			return acm::Error("failed to end one-shot command buffer");
		}

		// Collect only after unlocking: payload destructors must never run under the queue mutex.
		uint64_t submittedSerial = 0;
		const char* failure = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_queueMutex);
			if (queueSubmit(commandBuffer, nullptr, nullptr, VK_NULL_HANDLE, submittedSerial) != VK_SUCCESS)
				failure = "failed to submit one-shot command buffer";
			else if (vkQueueWaitIdle(m_queue) != VK_SUCCESS)
				failure = "failed to wait for one-shot command buffer";
		}
		vkDestroyCommandPool(m_device, pool, nullptr);
		if (failure)
			return acm::Error(failure);
		collectGarbage(submittedSerial);
		return {};
	}

	acm::Error Device::submitFrame(const FrameSubmission& frame, FrameSubmitResult& result)
	{
		result = {};
		// The swapchain image is first written as a color attachment, so the acquire only
		// has to complete before that stage; a renderer pre-pass's compute and transfers
		// run without waiting for it.
		VkSemaphoreSubmitInfo waitSemaphore = {};
		waitSemaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
		waitSemaphore.semaphore = frame.imageAvailable;
		waitSemaphore.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		VkSemaphoreSubmitInfo signalSemaphore = {};
		signalSemaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
		signalSemaphore.semaphore = frame.renderFinished;
		signalSemaphore.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		VkPresentInfoKHR presentInfo = {};
		presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		presentInfo.waitSemaphoreCount = 1;
		presentInfo.pWaitSemaphores = &frame.renderFinished;
		presentInfo.swapchainCount = 1;
		presentInfo.pSwapchains = &frame.swapChain;
		presentInfo.pImageIndices = &frame.imageIndex;
		const bool presents = frame.commandBuffer && frame.renderFinished && frame.swapChain;

		std::lock_guard<std::mutex> lock(m_queueMutex);
		if (vkResetFences(m_device, 1, &frame.inFlight) != VK_SUCCESS)
		{
			result.needsRecreate = true;
			return acm::Error("failed to reset frame fence");
		}
		if (presents && queueSubmit(frame.commandBuffer, &waitSemaphore, &signalSemaphore, frame.inFlight, result.serial) == VK_SUCCESS)
		{
			result.submitted = true;
			result.commandsSubmitted = true;
			const VkResult present = vkQueuePresentKHR(m_queue, &presentInfo);
			if (present == VK_ERROR_OUT_OF_DATE_KHR || present == VK_SUBOPTIMAL_KHR)
				result.needsRecreate = true;
			else if (present != VK_SUCCESS)
			{
				result.needsRecreate = true;
				return acm::Error("failed to present swapchain image");
			}
			return {};
		}

		// Nothing to present: consume the acquire semaphore and signal the fence so the frame
		// slot can be reused. The image stays acquired until the swapchain is rebuilt.
		result.needsRecreate = true;
		waitSemaphore.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		result.submitted = queueSubmit(VK_NULL_HANDLE, &waitSemaphore, nullptr, frame.inFlight, result.serial) == VK_SUCCESS;
		if (presents)
			return acm::Error("failed to submit frame command buffer");
		if (!result.submitted)
			return acm::Error("failed to release swapchain frame");
		return {};
	}

	// -----------------------------------------------------------------------------
	// Factories
	// -----------------------------------------------------------------------------

	acm::Buffer Device::createBuffer(size_t size, acm::BufferUsage usage)
	{
		auto inserted = emplaceResource(m_buffers, [this, size, usage]
										{ return Buffer(*this, size, usage); });
		if (!inserted.valid())
			return acm::Buffer(constructionError(std::move(inserted.error), "failed to create buffer"));
		return acm::Buffer(std::move(inserted.resource));
	}

	acm::Texture Device::createTexture(acm::Format format, acm::Extent2D extent, const acm::TextureConfig& config)
	{
		auto inserted = emplaceResource(m_textures, [this, format, extent, config]
										{ return Texture(*this, format, extent, config.mipmapped, config.storage); });
		if (!inserted.valid())
			return acm::Texture(constructionError(std::move(inserted.error), "failed to create texture"));
		return acm::Texture(std::move(inserted.resource));
	}

	acm::Sampler Device::createSampler(float maxAnisotropy)
	{
		auto inserted = emplaceResource(m_samplers, [this, maxAnisotropy]
										{ return Sampler(*this, maxAnisotropy); });
		if (!inserted.valid())
			return acm::Sampler(constructionError(std::move(inserted.error), "failed to create sampler"));
		return acm::Sampler(std::move(inserted.resource));
	}

	acm::Shader Device::createShader(const std::vector<char>& spirv)
	{
		auto inserted = emplaceResource(m_shaders, [this, &spirv]
										{ return Shader(*this, spirv); });
		if (!inserted.valid())
			return acm::Shader(constructionError(std::move(inserted.error), "failed to create shader module"));
		return acm::Shader(std::move(inserted.resource));
	}

	acm::DescriptorSetLayout Device::createDescriptorSetLayout(const std::vector<acm::DescriptorBinding>& bindings)
	{
		auto inserted = emplaceResource(m_descriptorSetLayouts, [this, &bindings]
										{ return DescriptorSetLayout(*this, bindings); });
		if (!inserted.valid())
			return acm::DescriptorSetLayout(constructionError(std::move(inserted.error), "failed to create descriptor set layout"));
		return acm::DescriptorSetLayout(std::move(inserted.resource));
	}

	acm::DescriptorSet Device::createDescriptorSet(const acm::DescriptorSetLayout& layout)
	{
		if (!layout.valid() || &layout.backend()->owner() != this)
			return acm::DescriptorSet(acm::Error("failed to create descriptor set from invalid layout"));
		auto inserted = emplaceResource(m_descriptorSets, [this, &layout]
										{ return DescriptorSet(*this, layout); });
		if (!inserted.valid())
			return acm::DescriptorSet(constructionError(std::move(inserted.error), "failed to create descriptor set"));
		return acm::DescriptorSet(std::move(inserted.resource));
	}

	acm::Pipeline Device::createPipeline(const acm::PipelineShaders& shaders, const acm::RenderTarget& target, const acm::PipelineConfig& config)
	{
		auto inserted = emplaceResource(m_pipelines, [this, &shaders, &target, &config]
										{ return Pipeline(*this, shaders, target, config); });
		if (!inserted.valid())
			return acm::Pipeline(constructionError(std::move(inserted.error), "failed to create pipeline"));
		return acm::Pipeline(std::move(inserted.resource));
	}

	acm::ComputePipeline Device::createComputePipeline(const acm::Shader& compute, const acm::DescriptorSetLayout& layout, const acm::ComputePipelineConfig& config)
	{
		if (!compute.valid() || &compute.backend()->owner() != this)
			return acm::ComputePipeline(acm::Error("failed to create compute pipeline from invalid shader"));
		if (layout.valid() && &layout.backend()->owner() != this)
			return acm::ComputePipeline(acm::Error("failed to create compute pipeline from invalid descriptor layout"));
		auto inserted = emplaceResource(m_computePipelines, [this, &compute, &layout, &config]
										{ return ComputePipeline(*this, compute, layout, config); });
		if (!inserted.valid())
			return acm::ComputePipeline(constructionError(std::move(inserted.error), "failed to create compute pipeline"));
		return acm::ComputePipeline(std::move(inserted.resource));
	}

	acm::RenderTarget Device::createRenderTarget(VkImage image, acm::Format format, acm::Extent2D extent, bool depth, acm::SampleCount samples)
	{
		auto inserted = emplaceResource(m_renderTargets, [this, image, format, extent, depth, samples]
										{ return RenderTarget(*this, image, format, extent, depth, samples); });
		if (!inserted.valid())
			return acm::RenderTarget(constructionError(std::move(inserted.error), "failed to create render target"));
		return acm::RenderTarget(std::move(inserted.resource));
	}

	acm::RenderTarget Device::createRenderTarget(const acm::Texture& texture, const acm::RenderTargetConfig& config)
	{
		if (!texture.valid() || &texture.backend()->owner() != this)
			return acm::RenderTarget(acm::Error("failed to create render target from invalid texture"));
		auto inserted = emplaceResource(m_renderTargets, [this, &texture, config]
										{ return RenderTarget(*this, texture, config); });
		if (!inserted.valid())
			return acm::RenderTarget(constructionError(std::move(inserted.error), "failed to create render target"));
		return acm::RenderTarget(std::move(inserted.resource));
	}

	void Device::retireSwapChainTarget(acm::RenderTarget& target)
	{
		if (RenderTarget* backend = target.backend())
			backend->releaseBorrowedImage();
		target.m_resource.forceInvalidate();
		target.reset();
	}

	acm::SwapChain Device::createSwapChain(const acm::Surface& surface, acm::SurfaceFormat format, acm::PresentMode presentMode, const acm::SwapChainConfig& config)
	{
		if (!surface.valid() || &surface.backend()->owner() != m_instance)
			return acm::SwapChain(acm::Error("failed to create swapchain from invalid surface"));
		auto inserted = emplaceResource(m_swapChains, [this, &surface, format, presentMode, config]
										{ return SwapChain(*this, surface, format, presentMode, config); });
		if (!inserted.valid())
			return acm::SwapChain(constructionError(std::move(inserted.error), "failed to create swapchain"));
		return acm::SwapChain(std::move(inserted.resource));
	}

	acm::CommandPool Device::createCommandPool()
	{
		auto inserted = emplaceResource(m_commandPools, [this]
										{ return CommandPool(*this); });
		if (!inserted.valid())
			return acm::CommandPool(constructionError(std::move(inserted.error), "failed to create command pool"));
		return acm::CommandPool(std::move(inserted.resource));
	}

	acm::CommandBuffer Device::allocateCommandBuffer(const acm::CommandPool& pool)
	{
		if (!pool.valid() || &pool.backend()->owner() != this)
			return acm::CommandBuffer(acm::Error("failed to allocate from invalid command pool"));

		auto inserted = emplaceResource(m_commandBuffers, [this, &pool]
										{ return CommandBuffer(*this, pool); });
		if (!inserted.valid())
			return acm::CommandBuffer(constructionError(std::move(inserted.error), "failed to allocate command buffer"));
		return acm::CommandBuffer(std::move(inserted.resource));
	}

	acm::Error Device::submitCommandBufferSync(const acm::CommandBuffer& commandBuffer)
	{
		if (!commandBuffer.valid() || &commandBuffer.backend()->owner() != this)
			return acm::Error("submitSync: invalid command buffer");
		VkCommandBuffer vkCommand = commandBuffer.backend()->vkCommandBuffer();
		uint64_t submittedSerial = 0;
		{
			std::lock_guard<std::mutex> lock(m_queueMutex);
			if (queueSubmit(vkCommand, nullptr, nullptr, VK_NULL_HANDLE, submittedSerial) != VK_SUCCESS)
				return acm::Error("submitSync: failed to submit");
			commandBuffer.backend()->markTexturesWritten();
			if (vkQueueWaitIdle(m_queue) != VK_SUCCESS)
				return acm::Error("submitSync: failed to wait for queue");
		}
		collectGarbage(submittedSerial);
		return {};
	}

	acm::Error Device::withQueue(const std::function<void(VkQueue)>& work)
	{
		if (!valid())
			return acm::Error("withQueue: invalid device");
		if (!work)
			return acm::Error("withQueue: missing callback");
		std::lock_guard<std::mutex> lock(m_queueMutex);
		work(m_queue);
		return {};
	}

	acm::Renderer Device::createRenderer(const acm::SwapChain& swapChain)
	{
		if (!swapChain.valid() || &swapChain.backend()->owner() != this)
			return acm::Renderer(acm::Error("failed to create renderer from invalid swapchain"));
		auto inserted = emplaceResource(m_renderers, [this, &swapChain]
										{ return Renderer(*this, swapChain); });
		if (!inserted.valid())
			return acm::Renderer(constructionError(std::move(inserted.error), "failed to create renderer"));
		return acm::Renderer(std::move(inserted.resource));
	}

	// -----------------------------------------------------------------------------
	// Internals
	// -----------------------------------------------------------------------------

	void Device::warnText(const std::string& text) const
	{
		m_instance->warn(text);
	}

	acm::Error Device::constructionError(acm::Error error, const char* fallback)
	{
		return error ? std::move(error) : acm::Error(fallback);
	}

	VkResult Device::queueSubmit(VkCommandBuffer commandBuffer, const VkSemaphoreSubmitInfo* waitSemaphore, const VkSemaphoreSubmitInfo* signalSemaphore, VkFence fence, uint64_t& submittedSerial)
	{
		VkCommandBufferSubmitInfo commandBufferInfo = {};
		commandBufferInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
		commandBufferInfo.commandBuffer = commandBuffer;
		VkSubmitInfo2 submitInfo = {};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
		submitInfo.waitSemaphoreInfoCount = waitSemaphore ? 1u : 0u;
		submitInfo.pWaitSemaphoreInfos = waitSemaphore;
		submitInfo.commandBufferInfoCount = commandBuffer ? 1u : 0u;
		submitInfo.pCommandBufferInfos = commandBuffer ? &commandBufferInfo : nullptr;
		submitInfo.signalSemaphoreInfoCount = signalSemaphore ? 1u : 0u;
		submitInfo.pSignalSemaphoreInfos = signalSemaphore;
		submittedSerial = m_lastSubmittedSerial.fetch_add(1, std::memory_order_relaxed) + 1;
		return vkQueueSubmit2(m_queue, 1, &submitInfo, fence);
	}

} // namespace acm::vulkan
