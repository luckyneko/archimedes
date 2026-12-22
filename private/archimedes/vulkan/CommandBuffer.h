/*
 *  Created by LuckyNeko on 24/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#pragma once

#include "archimedes/acmBuffer.h"
#include "archimedes/acmCommandPool.h"
#include "archimedes/acmComputePipeline.h"
#include "archimedes/acmDescriptorSet.h"
#include "archimedes/acmError.h"
#include "archimedes/acmPipeline.h"
#include "archimedes/acmRenderTarget.h"
#include "archimedes/acmTexture.h"
#include "archimedes/acmTypes.h"
#include "archimedes/RetainList.h"

#include <vulkan/vulkan.h>

#include <cstddef>

namespace acm::vulkan
{
	class Device;
	class Buffer;
	class Pipeline;
	class RenderTarget;

	// Move-only owner of a primary VkCommandBuffer allocated from an acm::CommandPool.
	// It retains the public pool wrapper so vkFreeCommandBuffers has a live pool.
	//
	// Recording state lives here, shared by every public wrapper copy: whether the buffer
	// is recording, the open rendering scope, the bound pipelines, how much of the
	// push-constant block has been written, and the sticky recording error. A recording
	// call that rejects its input records nothing and returns an error; the first such
	// error since begin() is kept (first error wins) and reported by recordingError() until
	// the next begin(). Recording is caller-synchronized.
	//
	// Every accepted call retains the public wrappers of what it recorded, so nothing the
	// GPU will read can be destroyed first. They are let go by the next begin(), or with
	// the command buffer. A rejected call retains nothing.
	class CommandBuffer
	{
	public:
		// Lifetime
		CommandBuffer() = default;
		CommandBuffer(acm::vulkan::Device& owner, const acm::CommandPool& pool);
		~CommandBuffer();
		CommandBuffer(const CommandBuffer&) = delete;
		CommandBuffer& operator=(const CommandBuffer&) = delete;
		CommandBuffer(CommandBuffer&& other) noexcept;
		CommandBuffer& operator=(CommandBuffer&& other) noexcept;

		// State
		acm::vulkan::Device& owner() const { return *m_owner; }
		bool valid() const { return m_owner && m_commandBuffer != VK_NULL_HANDLE && m_error.ok(); }
		// Construction error (a live payload never has one).
		acm::Error error() const { return m_error; }
		// The first rejected recording call since begin().
		acm::Error recordingError() const { return m_recordingError; }
		bool recording() const { return m_recording; }
		// Whether a beginRendering() scope is open.
		bool renderingActive() const { return m_renderingActive; }
		VkCommandBuffer vkCommandBuffer() const;

		// Recording
		acm::Error begin();
		acm::Error end();

		// Rendering
		acm::Error beginRendering(const acm::RenderTarget& target, float r, float g, float b, float a);
		acm::Error endRendering();
		acm::Error setViewportAndScissor(acm::Extent2D extent);
		acm::Error bindPipeline(const acm::Pipeline& pipeline);
		acm::Error bindDescriptorSet(const acm::Pipeline& pipeline, const acm::DescriptorSet& set, const uint32_t* dynamicOffset);
		acm::Error draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
		acm::Error bindVertexBuffer(const acm::Buffer& buffer);
		acm::Error bindIndexBuffer(const acm::Buffer& buffer);
		acm::Error drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance);

		// Transfer
		acm::Error copyTextureToBuffer(const acm::Texture& texture, const acm::Buffer& buffer);
		acm::Error fillBuffer(const acm::Buffer& buffer, uint32_t word, acm::ShaderStage stages);

		// Compute
		acm::Error bindComputePipeline(const acm::ComputePipeline& pipeline);
		acm::Error bindComputeDescriptorSet(const acm::ComputePipeline& pipeline, const acm::DescriptorSet& set);
		acm::Error dispatch(uint32_t groupsX, uint32_t groupsY, uint32_t groupsZ);

		// Push constants
		acm::Error pushConstants(const acm::Pipeline& pipeline, const void* data, size_t bytes);
		acm::Error pushConstants(const acm::ComputePipeline& pipeline, const void* data, size_t bytes);

		// Synchronization
		acm::Error bufferBarrier(const acm::Buffer& buffer, acm::ShaderStage srcStage, acm::ShaderStage dstStage);
		// `stages` is null for the layouts' assumed stages (acm::ImageLayout).
		acm::Error transitionImage(const acm::Texture& texture, acm::ImageLayout from, acm::ImageLayout to, const acm::ShaderStage* stages);

		// Submission
		// Marks every texture the recording renders into or transitions as written. For what
		// submits it, once it has.
		void markTexturesWritten() const;

	private:
		// Internals
		// "<call>: <reason>", the shape of every rejected-call error.
		static acm::Error callError(const char* call, const char* reason);
		// The error for a buffer whose usage lacks what `call` needs; `needs` says what.
		static acm::Error usageError(const char* call, const acm::vulkan::Buffer& buffer, const char* needs);
		// Why `bytes` from `data` cannot be pushed to a pipeline that declared `declared`, or no error.
		static acm::Error pushConstantsError(const void* data, size_t bytes, uint32_t declared);
		// Records a checked push to the device's range and counts what it wrote.
		void recordPushConstants(VkPipelineLayout layout, const void* data, uint32_t bytes);
		// Rejects `call` while its bound pipeline reads more push-constant bytes (`declared`)
		// than have been pushed since begin().
		acm::Error requirePushConstants(const char* call, uint32_t declared);
		// Records a barrier over the whole of `buffer`, from one use of it to another.
		void recordBufferBarrier(const acm::vulkan::Buffer& buffer, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess);
		// Binds the compute descriptor set the recording last bound, if it has one.
		void recordComputeDescriptorSet();
		acm::Error fail(const char* message);
		acm::Error fail(acm::Error error);
		acm::Error requireRecording(const char* call);
		acm::Error requireOutsideRendering(const char* call);
		bool graphicsPipelineCompatibleWith(const acm::vulkan::RenderTarget& target) const;
		void rememberGraphicsPipeline(const acm::vulkan::Pipeline& pipeline);
		void forgetGraphicsPipeline();
		void resetRecordingState();
		void release();

		acm::vulkan::Device* m_owner{nullptr};
		acm::CommandPool m_pool;
		acm::RenderTarget m_renderTarget;
		bool m_recording{false};
		bool m_renderingActive{false};
		bool m_graphicsPipelineBound{false};
		bool m_computePipelineBound{false};
		VkFormat m_graphicsPipelineColorFormat{VK_FORMAT_UNDEFINED};
		VkFormat m_graphicsPipelineDepthFormat{VK_FORMAT_UNDEFINED};
		VkSampleCountFlagBits m_graphicsPipelineSampleCount{VK_SAMPLE_COUNT_1_BIT};
		// What the bound pipelines declared they read (pushConstantBytes), and how many bytes
		// of the block, from offset 0, have been pushed since begin().
		uint32_t m_graphicsPipelinePushConstantBytes{0};
		uint32_t m_computePipelinePushConstantBytes{0};
		uint32_t m_pushConstantBytesPushed{0};
		// The last compute descriptor set bound since begin() and the layout it was bound with,
		// for fillBuffer() to bind again. m_retained keeps both alive.
		VkDescriptorSet m_computeDescriptorSet{VK_NULL_HANDLE};
		VkPipelineLayout m_computeDescriptorSetLayout{VK_NULL_HANDLE};
		VkCommandBuffer m_commandBuffer{VK_NULL_HANDLE};
		// What the current recording uses.
		acm::RetainList<acm::Buffer, acm::Texture, acm::Pipeline, acm::ComputePipeline, acm::DescriptorSet, acm::RenderTarget> m_retained;
		acm::Error m_recordingError;
		acm::Error m_error;
	};
} // namespace acm::vulkan
