/*
 *  Created by LuckyNeko on 24/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#include "archimedes/vulkan/CommandBuffer.h"

#include "archimedes/vulkan/Buffer.h"
#include "archimedes/vulkan/CommandPool.h"
#include "archimedes/vulkan/ComputePipeline.h"
#include "archimedes/vulkan/Convert.h"
#include "archimedes/vulkan/DescriptorSet.h"
#include "archimedes/vulkan/Device.h"
#include "archimedes/vulkan/Pipeline.h"
#include "archimedes/vulkan/RenderTarget.h"
#include "archimedes/vulkan/Texture.h"

#include <algorithm>
#include <string>
#include <utility>

namespace acm::vulkan
{
	// -----------------------------------------------------------------------------
	// Lifetime
	// -----------------------------------------------------------------------------

	CommandBuffer::CommandBuffer(Device& owner, const acm::CommandPool& pool)
	{
		if (!pool.valid() || !pool.backend() || &pool.backend()->owner() != &owner)
		{
			m_error = acm::Error("failed to allocate command buffer from invalid pool");
			return;
		}
		m_owner = &owner;
		const VkCommandPool vkPool = pool.backend()->vkCommandPool();
		if (!vkPool)
		{
			m_error = acm::Error("failed to allocate command buffer from invalid pool");
			return;
		}
		VkCommandBufferAllocateInfo allocationInfo = {};
		allocationInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocationInfo.commandPool = vkPool;
		allocationInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocationInfo.commandBufferCount = 1;
		if (vkAllocateCommandBuffers(owner.vkDevice(), &allocationInfo, &m_commandBuffer) != VK_SUCCESS)
		{
			m_error = acm::Error("failed to allocate command buffer");
			return;
		}
		m_pool = pool;
	}

	CommandBuffer::~CommandBuffer()
	{
		release();
	}

	CommandBuffer::CommandBuffer(CommandBuffer&& other) noexcept
	{
		*this = std::move(other);
	}

	CommandBuffer& CommandBuffer::operator=(CommandBuffer&& other) noexcept
	{
		if (this == &other)
			return *this;
		release();
		m_owner = std::exchange(other.m_owner, nullptr);
		m_pool = std::move(other.m_pool);
		m_renderTarget = std::move(other.m_renderTarget);
		m_recording = std::exchange(other.m_recording, false);
		m_renderingActive = std::exchange(other.m_renderingActive, false);
		m_graphicsPipelineBound = std::exchange(other.m_graphicsPipelineBound, false);
		m_computePipelineBound = std::exchange(other.m_computePipelineBound, false);
		m_graphicsPipelineColorFormat = std::exchange(other.m_graphicsPipelineColorFormat, VK_FORMAT_UNDEFINED);
		m_graphicsPipelineDepthFormat = std::exchange(other.m_graphicsPipelineDepthFormat, VK_FORMAT_UNDEFINED);
		m_graphicsPipelineSampleCount = std::exchange(other.m_graphicsPipelineSampleCount, VK_SAMPLE_COUNT_1_BIT);
		m_graphicsPipelinePushConstantBytes = std::exchange(other.m_graphicsPipelinePushConstantBytes, 0u);
		m_computePipelinePushConstantBytes = std::exchange(other.m_computePipelinePushConstantBytes, 0u);
		m_pushConstantBytesPushed = std::exchange(other.m_pushConstantBytesPushed, 0u);
		m_computeDescriptorSet = std::exchange(other.m_computeDescriptorSet, VK_NULL_HANDLE);
		m_computeDescriptorSetLayout = std::exchange(other.m_computeDescriptorSetLayout, VK_NULL_HANDLE);
		m_commandBuffer = std::exchange(other.m_commandBuffer, VK_NULL_HANDLE);
		m_recordingError = std::move(other.m_recordingError);
		m_error = std::move(other.m_error);
		m_retained = std::move(other.m_retained);
		return *this;
	}

	// -----------------------------------------------------------------------------
	// State
	// -----------------------------------------------------------------------------

	VkCommandBuffer CommandBuffer::vkCommandBuffer() const
	{
		return m_commandBuffer;
	}

	// -----------------------------------------------------------------------------
	// Recording
	// -----------------------------------------------------------------------------

	acm::Error CommandBuffer::begin()
	{
		resetRecordingState();
		m_retained.clear();
		// A recording abandoned without end() (a caller returning early on an error) is
		// still in the recording state, where vkBeginCommandBuffer is not allowed; reset it
		// first. The pool is created with RESET_COMMAND_BUFFER_BIT.
		if (std::exchange(m_recording, false) && vkResetCommandBuffer(m_commandBuffer, 0) != VK_SUCCESS)
			return fail("failed to reset abandoned command buffer recording");
		VkCommandBufferBeginInfo beginInfo = {};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		if (vkBeginCommandBuffer(m_commandBuffer, &beginInfo) != VK_SUCCESS)
			return fail("failed to begin command buffer");
		m_recording = true;
		return {};
	}

	acm::Error CommandBuffer::end()
	{
		if (acm::Error error = requireRecording("end"))
			return error;
		// An open rendering scope would make vkEndCommandBuffer invalid: close it, and
		// report the missing endRendering().
		acm::Error scopeError;
		if (m_renderingActive)
		{
			scopeError = fail("end: a rendering scope is still active; call endRendering() first");
			endRendering();
		}
		m_recording = false;
		if (vkEndCommandBuffer(m_commandBuffer) != VK_SUCCESS)
			return fail("failed to end command buffer");
		return scopeError;
	}

	// -----------------------------------------------------------------------------
	// Rendering
	// -----------------------------------------------------------------------------

	acm::Error CommandBuffer::beginRendering(const acm::RenderTarget& target, float r, float g, float b, float a)
	{
		if (acm::Error error = requireRecording("beginRendering"))
			return error;
		if (m_renderingActive)
			return fail("rendering scope already active");
		const RenderTarget* backendTarget = target.backend();
		if (!backendTarget)
			return fail("failed to begin rendering from invalid render target");
		if (&owner() != &backendTarget->owner())
			return fail("failed to begin rendering: render target is owned by another device");
		if (m_graphicsPipelineBound && !graphicsPipelineCompatibleWith(*backendTarget))
			return fail("bound graphics pipeline is incompatible with render target");
		if (!backendTarget->beginRendering(m_commandBuffer, r, g, b, a))
			return fail("failed to begin rendering");
		m_renderTarget = target;
		m_renderingActive = true;
		m_retained.keep(target);
		return {};
	}

	acm::Error CommandBuffer::endRendering()
	{
		if (acm::Error error = requireRecording("endRendering"))
			return error;
		if (!m_renderingActive)
			return fail("endRendering: no rendering scope is active");
		acm::RenderTarget target = std::move(m_renderTarget);
		m_renderTarget.reset();
		m_renderingActive = false;
		// A pipeline binding is scoped to its rendering pass: forget it here so a pipeline
		// bound for this target isn't judged against the next beginRendering's target (a
		// different one, e.g. an offscreen pre-pass followed by the swapchain pass, would
		// otherwise fail the compatibility check even though the caller rebinds in the next
		// scope). A draw without a rebind still trips the m_graphicsPipelineBound guard.
		forgetGraphicsPipeline();
		if (const RenderTarget* backendTarget = target.backend())
		{
			backendTarget->endRendering(m_commandBuffer);
			return {};
		}
		// The target was retired mid-scope (swapchain recreation): still close the scope
		// so the buffer can end, but the recording is not usable.
		vkCmdEndRendering(m_commandBuffer);
		return fail("endRendering: the render target was invalidated while rendering");
	}

	acm::Error CommandBuffer::setViewportAndScissor(acm::Extent2D extent)
	{
		if (acm::Error error = requireRecording("setViewportAndScissor"))
			return error;
		if (extent.width == 0 || extent.height == 0)
			return fail("setViewportAndScissor: extent must be non-zero");
		VkViewport viewport = {};
		viewport.width = float(extent.width);
		viewport.height = float(extent.height);
		viewport.minDepth = 0.0f;
		viewport.maxDepth = 1.0f;
		vkCmdSetViewport(m_commandBuffer, 0, 1, &viewport);
		VkRect2D scissor = {};
		scissor.extent = {extent.width, extent.height};
		vkCmdSetScissor(m_commandBuffer, 0, 1, &scissor);
		return {};
	}

	acm::Error CommandBuffer::bindPipeline(const acm::Pipeline& pipeline)
	{
		if (acm::Error error = requireRecording("bindPipeline"))
			return error;
		const Pipeline* native = pipeline.backend();
		// A rejected bind leaves no pipeline bound, so a following draw fails too.
		if (!native || !native->vkPipeline())
		{
			forgetGraphicsPipeline();
			return fail("invalid graphics pipeline");
		}
		if (&owner() != &native->owner())
		{
			forgetGraphicsPipeline();
			return fail("failed to bind graphics pipeline owned by another device");
		}
		if (m_renderingActive)
		{
			const RenderTarget* target = m_renderTarget.backend();
			if (!target || !native->compatibleWith(*target))
			{
				forgetGraphicsPipeline();
				return fail("graphics pipeline is incompatible with active render target");
			}
		}
		vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, native->vkPipeline());
		rememberGraphicsPipeline(*native);
		m_retained.keep(pipeline);
		return {};
	}

	acm::Error CommandBuffer::bindDescriptorSet(const acm::Pipeline& pipeline, const acm::DescriptorSet& set, const uint32_t* dynamicOffset)
	{
		constexpr const char* call = "bindDescriptorSet";
		if (acm::Error error = requireRecording(call))
			return error;
		const Pipeline* nativePipeline = pipeline.backend();
		const DescriptorSet* nativeSet = set.backend();
		if (!nativePipeline || !nativePipeline->vkLayout())
			return fail(callError(call, "invalid graphics pipeline"));
		if (!nativeSet || !nativeSet->vkDescriptorSet())
			return fail(callError(call, "invalid descriptor set"));
		if (&owner() != &nativePipeline->owner())
			return fail(callError(call, "pipeline is owned by another device"));
		if (&owner() != &nativeSet->owner())
			return fail(callError(call, "descriptor set is owned by another device"));
		if (!nativePipeline->hasDescriptorLayout())
			return fail(callError(call, "the pipeline was created without a descriptor layout"));
		if (!nativePipeline->acceptsDescriptorSet(*nativeSet))
			return fail(callError(call, "the descriptor set's layout does not match the pipeline's descriptor layout"));
		const uint32_t dynamicOffsetCount = dynamicOffset ? 1u : 0u;
		if (nativeSet->dynamicDescriptorCount() != dynamicOffsetCount)
			return fail(callError(call, dynamicOffset ? "a dynamic offset needs a set with exactly one UniformBufferDynamic descriptor"
													  : "the set has UniformBufferDynamic descriptors; bind it with a dynamic offset"));
		if (dynamicOffset)
		{
			const size_t offset = *dynamicOffset;
			const size_t alignment = owner().minUniformBufferOffsetAlignment();
			if (alignment > 1 && offset % alignment != 0)
				return fail(acm::Error(std::string(call) + ": dynamic offset " + std::to_string(offset) + " is not a multiple of minUniformBufferOffsetAlignment " + std::to_string(alignment)));
			size_t range = 0;
			size_t bufferSize = 0;
			if (nativeSet->dynamicBufferExtent(range, bufferSize) && offset + range > bufferSize)
				return fail(acm::Error(std::string(call) + ": dynamic offset " + std::to_string(offset) + " plus element size " + std::to_string(range) + " exceeds the buffer size " + std::to_string(bufferSize)));
		}
		const VkDescriptorSet descriptorSet = nativeSet->vkDescriptorSet();
		vkCmdBindDescriptorSets(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, nativePipeline->vkLayout(), 0, 1, &descriptorSet, dynamicOffsetCount, dynamicOffset);
		m_retained.keep(pipeline);
		m_retained.keep(set);
		return {};
	}

	acm::Error CommandBuffer::draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
	{
		if (acm::Error error = requireRecording("draw"))
			return error;
		if (!m_renderTarget.valid() || !m_graphicsPipelineBound)
			return fail("draw requires an active render target and a compatible graphics pipeline");
		if (acm::Error error = requirePushConstants("draw", m_graphicsPipelinePushConstantBytes))
			return error;
		vkCmdDraw(m_commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
		return {};
	}

	acm::Error CommandBuffer::bindVertexBuffer(const acm::Buffer& buffer)
	{
		constexpr const char* call = "bindVertexBuffer";
		if (acm::Error error = requireRecording(call))
			return error;
		const Buffer* native = buffer.backend();
		if (!native || !native->vkBuffer())
			return fail(callError(call, "invalid vertex buffer"));
		if (&owner() != &native->owner())
			return fail(callError(call, "vertex buffer is owned by another device"));
		if (!(native->vkUsage() & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
			return fail(usageError(call, *native, "a vertex buffer; create it with BufferUsage::Vertex"));
		const VkBuffer vkBuffer = native->vkBuffer();
		const VkDeviceSize offset = 0;
		vkCmdBindVertexBuffers(m_commandBuffer, 0, 1, &vkBuffer, &offset);
		m_retained.keep(buffer);
		return {};
	}

	acm::Error CommandBuffer::bindIndexBuffer(const acm::Buffer& buffer)
	{
		constexpr const char* call = "bindIndexBuffer";
		if (acm::Error error = requireRecording(call))
			return error;
		const Buffer* native = buffer.backend();
		if (!native || !native->vkBuffer())
			return fail(callError(call, "invalid index buffer"));
		if (&owner() != &native->owner())
			return fail(callError(call, "index buffer is owned by another device"));
		if (!(native->vkUsage() & VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
			return fail(usageError(call, *native, "an index buffer; create it with BufferUsage::Index"));
		vkCmdBindIndexBuffer(m_commandBuffer, native->vkBuffer(), 0, VK_INDEX_TYPE_UINT32);
		m_retained.keep(buffer);
		return {};
	}

	acm::Error CommandBuffer::drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance)
	{
		if (acm::Error error = requireRecording("drawIndexed"))
			return error;
		if (!m_renderTarget.valid() || !m_graphicsPipelineBound)
			return fail("indexed draw requires an active render target and a compatible graphics pipeline");
		if (acm::Error error = requirePushConstants("drawIndexed", m_graphicsPipelinePushConstantBytes))
			return error;
		vkCmdDrawIndexed(m_commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
		return {};
	}

	// -----------------------------------------------------------------------------
	// Transfer
	// -----------------------------------------------------------------------------

	acm::Error CommandBuffer::copyTextureToBuffer(const acm::Texture& texture, const acm::Buffer& buffer)
	{
		constexpr const char* call = "copyTextureToBuffer";
		if (acm::Error error = requireRecording(call))
			return error;
		const Texture* nativeTexture = texture.backend();
		const Buffer* nativeBuffer = buffer.backend();
		if (acm::Error error = requireOutsideRendering(call))
			return error;
		if (!nativeTexture || !nativeTexture->vkImage())
			return fail(callError(call, "invalid texture"));
		if (!nativeBuffer || !nativeBuffer->vkBuffer())
			return fail(callError(call, "invalid buffer"));
		if (&owner() != &nativeTexture->owner())
			return fail(callError(call, "texture is owned by another device"));
		if (&owner() != &nativeBuffer->owner())
			return fail(callError(call, "buffer is owned by another device"));
		// Copies go through the color aspect, so depth formats (and Undefined) are out.
		const size_t texelSize = isDepthFormat(nativeTexture->format()) ? 0 : bytesPerPixel(nativeTexture->format());
		if (texelSize == 0)
			return fail(callError(call, "only color textures can be copied to a buffer"));
		// A Storage buffer is a transfer destination for fillBuffer alone, which orders itself
		// against the shaders that use one. Nothing orders a copy against them.
		if (!(nativeBuffer->vkUsage() & VK_BUFFER_USAGE_TRANSFER_DST_BIT) || nativeBuffer->usage() == acm::BufferUsage::Storage)
			return fail(usageError(call, *nativeBuffer, "a transfer destination; create it with BufferUsage::TransferDst"));
		const acm::Extent2D extent = nativeTexture->extent();
		const size_t required = size_t(extent.width) * extent.height * texelSize;
		if (nativeBuffer->size() < required)
			return fail(acm::Error(std::string(call) + ": buffer is too small (" + std::to_string(nativeBuffer->size()) + " bytes, the texture needs " + std::to_string(required) + ")"));
		nativeTexture->recordCopyToBuffer(m_commandBuffer, *nativeBuffer);
		m_retained.keep(texture);
		m_retained.keep(buffer);
		return {};
	}

	acm::Error CommandBuffer::fillBuffer(const acm::Buffer& buffer, uint32_t word, acm::ShaderStage stages)
	{
		constexpr const char* call = "fillBuffer";
		if (acm::Error error = requireRecording(call))
			return error;
		const Buffer* native = buffer.backend();
		if (acm::Error error = requireOutsideRendering(call))
			return error;
		if (!native || !native->vkBuffer())
			return fail(callError(call, "invalid buffer"));
		if (&owner() != &native->owner())
			return fail(callError(call, "buffer is owned by another device"));
		if (native->usage() != acm::BufferUsage::Storage)
			return fail(usageError(call, *native, "one to fill; create it with BufferUsage::Storage"));
		if (native->size() % 4 != 0)
			return fail(callError(call, "the buffer's size must be a multiple of 4 bytes"));
		if (uint32_t(stages) == 0)
			return fail(callError(call, "stages must be non-empty"));
		constexpr VkAccessFlags2 shaderAccess = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
		const VkPipelineStageFlags2 shaders = toVkPipelineStage(stages);
		// A fill before this one is waited for directly: its own barrier ends at `stages`, and
		// MoltenVK drops a dependency chained through a stage nothing between uses.
		recordBufferBarrier(*native, shaders | VK_PIPELINE_STAGE_2_TRANSFER_BIT, shaderAccess | VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
		vkCmdFillBuffer(m_commandBuffer, native->vkBuffer(), 0, VK_WHOLE_SIZE, word);
		recordBufferBarrier(*native, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, shaders, shaderAccess);
		// Vulkan keeps the bound set across a fill. MoltenVK 1.4.1 loses it when the fill and the
		// next dispatch share a Metal encoder (docs/ROUGH-EDGES.md), so it is bound again.
		recordComputeDescriptorSet();
		m_retained.keep(buffer);
		return {};
	}

	// -----------------------------------------------------------------------------
	// Compute
	// -----------------------------------------------------------------------------

	acm::Error CommandBuffer::bindComputePipeline(const acm::ComputePipeline& pipeline)
	{
		constexpr const char* call = "bindComputePipeline";
		if (acm::Error error = requireRecording(call))
			return error;
		const ComputePipeline* native = pipeline.backend();
		if (!native || !native->vkPipeline())
		{
			m_computePipelineBound = false;
			return fail(callError(call, "invalid compute pipeline"));
		}
		if (&owner() != &native->owner())
		{
			m_computePipelineBound = false;
			return fail(callError(call, "compute pipeline is owned by another device"));
		}
		vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, native->vkPipeline());
		m_computePipelineBound = true;
		m_computePipelinePushConstantBytes = native->pushConstantBytes();
		m_retained.keep(pipeline);
		return {};
	}

	acm::Error CommandBuffer::bindComputeDescriptorSet(const acm::ComputePipeline& pipeline, const acm::DescriptorSet& set)
	{
		constexpr const char* call = "bindComputeDescriptorSet";
		if (acm::Error error = requireRecording(call))
			return error;
		const ComputePipeline* nativePipeline = pipeline.backend();
		const DescriptorSet* nativeSet = set.backend();
		if (!nativePipeline || !nativePipeline->vkLayout())
			return fail(callError(call, "invalid compute pipeline"));
		if (!nativeSet || !nativeSet->vkDescriptorSet())
			return fail(callError(call, "invalid descriptor set"));
		if (&owner() != &nativePipeline->owner())
			return fail(callError(call, "compute pipeline is owned by another device"));
		if (&owner() != &nativeSet->owner())
			return fail(callError(call, "descriptor set is owned by another device"));
		if (!nativePipeline->hasDescriptorLayout())
			return fail(callError(call, "the compute pipeline was created without a descriptor layout"));
		if (!nativePipeline->acceptsDescriptorSet(*nativeSet))
			return fail(callError(call, "the descriptor set's layout does not match the compute pipeline's descriptor layout"));
		if (nativeSet->dynamicDescriptorCount() != 0)
			return fail(callError(call, "the set has UniformBufferDynamic descriptors, which a compute bind gives no offset"));
		m_computeDescriptorSet = nativeSet->vkDescriptorSet();
		m_computeDescriptorSetLayout = nativePipeline->vkLayout();
		recordComputeDescriptorSet();
		m_retained.keep(pipeline);
		m_retained.keep(set);
		return {};
	}

	acm::Error CommandBuffer::dispatch(uint32_t groupsX, uint32_t groupsY, uint32_t groupsZ)
	{
		constexpr const char* call = "dispatch";
		if (acm::Error error = requireRecording(call))
			return error;
		if (acm::Error error = requireOutsideRendering(call))
			return error;
		if (!m_computePipelineBound)
			return fail(callError(call, "requires a bound compute pipeline"));
		if (acm::Error error = requirePushConstants(call, m_computePipelinePushConstantBytes))
			return error;
		const uint32_t* maxGroups = owner().properties().limits.maxComputeWorkGroupCount;
		if (groupsX > maxGroups[0] || groupsY > maxGroups[1] || groupsZ > maxGroups[2])
			return fail(acm::Error(std::string(call) + ": group count (" + std::to_string(groupsX) + ", " + std::to_string(groupsY) + ", " + std::to_string(groupsZ) + ") exceeds the device's maxComputeWorkGroupCount (" + std::to_string(maxGroups[0]) + ", " + std::to_string(maxGroups[1]) + ", " + std::to_string(maxGroups[2]) + ")"));
		vkCmdDispatch(m_commandBuffer, groupsX, groupsY, groupsZ);
		return {};
	}

	// -----------------------------------------------------------------------------
	// Push constants
	// -----------------------------------------------------------------------------

	acm::Error CommandBuffer::pushConstants(const acm::Pipeline& pipeline, const void* data, size_t bytes)
	{
		constexpr const char* call = "pushConstants";
		if (acm::Error error = requireRecording(call))
			return error;
		const Pipeline* native = pipeline.backend();
		if (!native || !native->vkLayout())
			return fail(callError(call, "invalid graphics pipeline"));
		if (&owner() != &native->owner())
			return fail(callError(call, "pipeline is owned by another device"));
		if (acm::Error error = pushConstantsError(data, bytes, native->pushConstantBytes()))
			return fail(std::move(error));
		recordPushConstants(native->vkLayout(), data, uint32_t(bytes));
		m_retained.keep(pipeline);
		return {};
	}

	acm::Error CommandBuffer::pushConstants(const acm::ComputePipeline& pipeline, const void* data, size_t bytes)
	{
		constexpr const char* call = "pushConstants";
		if (acm::Error error = requireRecording(call))
			return error;
		const ComputePipeline* native = pipeline.backend();
		if (!native || !native->vkLayout())
			return fail(callError(call, "invalid compute pipeline"));
		if (&owner() != &native->owner())
			return fail(callError(call, "compute pipeline is owned by another device"));
		if (acm::Error error = pushConstantsError(data, bytes, native->pushConstantBytes()))
			return fail(std::move(error));
		recordPushConstants(native->vkLayout(), data, uint32_t(bytes));
		m_retained.keep(pipeline);
		return {};
	}

	// -----------------------------------------------------------------------------
	// Synchronization
	// -----------------------------------------------------------------------------

	acm::Error CommandBuffer::bufferBarrier(const acm::Buffer& buffer, acm::ShaderStage srcStage, acm::ShaderStage dstStage)
	{
		constexpr const char* call = "bufferBarrier";
		if (acm::Error error = requireRecording(call))
			return error;
		const Buffer* native = buffer.backend();
		// Without dynamicRenderingLocalRead a pipeline barrier is not allowed inside a
		// vkCmdBeginRendering scope.
		if (acm::Error error = requireOutsideRendering(call))
			return error;
		if (!native || !native->vkBuffer())
			return fail(callError(call, "invalid buffer"));
		if (&owner() != &native->owner())
			return fail(callError(call, "buffer is owned by another device"));
		if (uint32_t(srcStage) == 0 || uint32_t(dstStage) == 0)
			return fail(callError(call, "source and destination stages must be non-empty"));
		constexpr VkAccessFlags2 access = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
		recordBufferBarrier(*native, toVkPipelineStage(srcStage), access, toVkPipelineStage(dstStage), access);
		m_retained.keep(buffer);
		return {};
	}

	acm::Error CommandBuffer::transitionImage(const acm::Texture& texture, acm::ImageLayout from, acm::ImageLayout to, const acm::ShaderStage* stages)
	{
		constexpr const char* call = "transitionImage";
		if (acm::Error error = requireRecording(call))
			return error;
		const Texture* native = texture.backend();
		if (acm::Error error = requireOutsideRendering(call))
			return error;
		if (!native || !native->vkImage())
			return fail(callError(call, "invalid texture"));
		if (&owner() != &native->owner())
			return fail(callError(call, "texture is owned by another device"));
		if (isDepthFormat(native->format()))
			return fail(callError(call, "depth textures are not supported"));
		if (to == acm::ImageLayout::Undefined)
			return fail(callError(call, "cannot transition to ImageLayout::Undefined"));
		if (stages && uint32_t(*stages) == 0)
			return fail(callError(call, "stages must be non-empty"));
		native->recordTransition(m_commandBuffer, from, to, stages);
		m_retained.keep(texture);
		return {};
	}

	// -----------------------------------------------------------------------------
	// Submission
	// -----------------------------------------------------------------------------

	void CommandBuffer::markTexturesWritten() const
	{
		for (const acm::RenderTarget& target : m_retained.held<acm::RenderTarget>())
		{
			if (const Texture* texture = target.texture().backend())
				texture->markWritten();
		}
		for (const acm::Texture& texture : m_retained.held<acm::Texture>())
			texture.backend()->markWritten();
	}

	// -----------------------------------------------------------------------------
	// Internals
	// -----------------------------------------------------------------------------

	acm::Error CommandBuffer::callError(const char* call, const char* reason)
	{
		return acm::Error(std::string(call) + ": " + reason);
	}

	acm::Error CommandBuffer::usageError(const char* call, const Buffer& buffer, const char* needs)
	{
		return acm::Error(std::string(call) + ": a BufferUsage::" + bufferUsageName(buffer.usage()) + " buffer cannot be used as " + needs);
	}

	acm::Error CommandBuffer::pushConstantsError(const void* data, size_t bytes, uint32_t declared)
	{
		if (declared == 0)
			return callError("pushConstants", "the pipeline was created without push constants");
		if (!data || bytes == 0 || bytes % 4 != 0)
			return callError("pushConstants", "push a non-zero multiple of 4 bytes, from non-null data");
		if (bytes > declared)
			return acm::Error("pushConstants: " + std::to_string(bytes) + " bytes exceed the " + std::to_string(declared) + " the pipeline declared");
		return {};
	}

	void CommandBuffer::recordPushConstants(VkPipelineLayout layout, const void* data, uint32_t bytes)
	{
		// Every stage of the device's range, so each of them reads these bytes: the block is
		// one, whichever pipeline it was pushed through.
		vkCmdPushConstants(m_commandBuffer, layout, owner().pushConstantRange().stageFlags, 0, bytes, data);
		m_pushConstantBytesPushed = std::max(m_pushConstantBytesPushed, bytes);
	}

	acm::Error CommandBuffer::requirePushConstants(const char* call, uint32_t declared)
	{
		if (m_pushConstantBytesPushed >= declared)
			return {};
		return fail(acm::Error(std::string(call) + ": the bound pipeline reads " + std::to_string(declared) + " bytes of push constants and " + std::to_string(m_pushConstantBytesPushed) + " have been pushed since begin(); call pushConstants first"));
	}

	void CommandBuffer::recordBufferBarrier(const Buffer& buffer, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
	{
		VkBufferMemoryBarrier2 barrier = {};
		barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
		barrier.srcStageMask = srcStage;
		barrier.srcAccessMask = srcAccess;
		barrier.dstStageMask = dstStage;
		barrier.dstAccessMask = dstAccess;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.buffer = buffer.vkBuffer();
		barrier.size = VK_WHOLE_SIZE;
		VkDependencyInfo dependency = {};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dependency.bufferMemoryBarrierCount = 1;
		dependency.pBufferMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2(m_commandBuffer, &dependency);
	}

	void CommandBuffer::recordComputeDescriptorSet()
	{
		if (m_computeDescriptorSet)
			vkCmdBindDescriptorSets(m_commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, m_computeDescriptorSetLayout, 0, 1, &m_computeDescriptorSet, 0, nullptr);
	}

	acm::Error CommandBuffer::fail(const char* message)
	{
		return fail(acm::Error(message));
	}

	acm::Error CommandBuffer::fail(acm::Error error)
	{
		if (!m_recordingError)
			m_recordingError = error;
		return error;
	}

	acm::Error CommandBuffer::requireRecording(const char* call)
	{
		if (m_recording)
			return {};
		return fail(callError(call, "command buffer is not recording; call begin() first"));
	}

	acm::Error CommandBuffer::requireOutsideRendering(const char* call)
	{
		if (!m_renderingActive)
			return {};
		return fail(callError(call, "not allowed inside a rendering scope; call endRendering() first"));
	}

	bool CommandBuffer::graphicsPipelineCompatibleWith(const RenderTarget& target) const
	{
		return m_graphicsPipelineColorFormat == target.colorFormat() && m_graphicsPipelineDepthFormat == target.depthFormat() && m_graphicsPipelineSampleCount == target.sampleCount();
	}

	void CommandBuffer::rememberGraphicsPipeline(const Pipeline& pipeline)
	{
		m_graphicsPipelineBound = true;
		m_graphicsPipelineColorFormat = pipeline.colorFormat();
		m_graphicsPipelineDepthFormat = pipeline.depthFormat();
		m_graphicsPipelineSampleCount = pipeline.sampleCount();
		m_graphicsPipelinePushConstantBytes = pipeline.pushConstantBytes();
	}

	void CommandBuffer::forgetGraphicsPipeline()
	{
		m_graphicsPipelineBound = false;
		m_graphicsPipelineColorFormat = VK_FORMAT_UNDEFINED;
		m_graphicsPipelineDepthFormat = VK_FORMAT_UNDEFINED;
		m_graphicsPipelineSampleCount = VK_SAMPLE_COUNT_1_BIT;
		m_graphicsPipelinePushConstantBytes = 0;
	}

	void CommandBuffer::resetRecordingState()
	{
		m_recordingError = {};
		m_renderTarget.reset();
		m_renderingActive = false;
		m_computePipelineBound = false;
		m_computePipelinePushConstantBytes = 0;
		m_pushConstantBytesPushed = 0;
		m_computeDescriptorSet = VK_NULL_HANDLE;
		m_computeDescriptorSetLayout = VK_NULL_HANDLE;
		forgetGraphicsPipeline();
	}

	void CommandBuffer::release()
	{
		resetRecordingState();
		m_recording = false;
		const VkCommandBuffer commandBuffer = std::exchange(m_commandBuffer, VK_NULL_HANDLE);
		const VkCommandPool commandPool = m_pool.valid() ? m_pool.backend()->vkCommandPool() : VK_NULL_HANDLE;
		Device* owner = std::exchange(m_owner, nullptr);
		if (owner && commandPool && commandBuffer)
			vkFreeCommandBuffers(owner->vkDevice(), commandPool, 1, &commandBuffer);
		m_retained.release();
		m_pool.reset();
	}

} // namespace acm::vulkan
