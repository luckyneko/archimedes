/*
 *  Created by LuckyNeko on 24/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#include "archimedes/vulkan/ComputePipeline.h"

#include "archimedes/vulkan/DescriptorSet.h"
#include "archimedes/vulkan/DescriptorSetLayout.h"
#include "archimedes/vulkan/Device.h"
#include "archimedes/vulkan/Shader.h"

#include <string>
#include <utility>

namespace acm::vulkan
{

	// -----------------------------------------------------------------------------
	// Lifetime
	// -----------------------------------------------------------------------------

	ComputePipeline::ComputePipeline(Device& owner, const acm::Shader& compute, const acm::DescriptorSetLayout& layout, const acm::ComputePipelineConfig& config)
	{
		if (!compute.valid() || !compute.backend() || &compute.backend()->owner() != &owner)
		{
			m_error = acm::Error("failed to create compute pipeline from invalid shader");
			return;
		}
		if (layout.valid() && (!layout.backend() || &layout.backend()->owner() != &owner))
		{
			m_error = acm::Error("failed to create compute pipeline from descriptor layout owned by another device");
			return;
		}
		const uint32_t maxPushConstants = owner.properties().limits.maxPushConstantsSize;
		if (config.pushConstantBytes % 4 != 0 || config.pushConstantBytes > maxPushConstants)
		{
			m_error = acm::Error("failed to create compute pipeline: push constants of " + std::to_string(config.pushConstantBytes) + " bytes must be a multiple of 4 and at most the device's maxPushConstantsSize " + std::to_string(maxPushConstants));
			return;
		}
		m_owner = &owner;
		m_pushConstantBytes = config.pushConstantBytes;
		const VkShaderModule shaderModule = compute.backend()->vkShaderModule();
		const VkDescriptorSetLayout setLayout = layout.valid() ? layout.backend()->vkLayout() : VK_NULL_HANDLE;
		if (!shaderModule || (layout.valid() && !setLayout))
		{
			m_error = acm::Error("failed to create compute pipeline from invalid shader or descriptor layout");
			return;
		}

		VkPipelineLayoutCreateInfo layoutInfo = {};
		layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		if (setLayout)
		{
			layoutInfo.setLayoutCount = 1;
			layoutInfo.pSetLayouts = &setLayout;
		}
		VkPushConstantRange pushConstants = {};
		pushConstants.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		pushConstants.size = m_pushConstantBytes;
		if (m_pushConstantBytes > 0)
		{
			layoutInfo.pushConstantRangeCount = 1;
			layoutInfo.pPushConstantRanges = &pushConstants;
		}
		if (vkCreatePipelineLayout(owner.vkDevice(), &layoutInfo, nullptr, &m_layout) != VK_SUCCESS)
		{
			m_error = acm::Error("failed to create compute pipeline layout");
			return;
		}

		VkPipelineShaderStageCreateInfo stage = {};
		stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		stage.module = shaderModule;
		stage.pName = "main";
		VkComputePipelineCreateInfo pipelineInfo = {};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		pipelineInfo.stage = stage;
		pipelineInfo.layout = m_layout;
		if (vkCreateComputePipelines(owner.vkDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_pipeline) != VK_SUCCESS)
		{
			m_error = acm::Error("failed to create compute pipeline");
			return;
		}

		if (layout.valid())
		{
			m_descriptorLayout = layout;
			m_descriptorLayoutIdentity = m_descriptorLayout.backend();
		}
	}

	ComputePipeline::~ComputePipeline()
	{
		release();
	}

	ComputePipeline::ComputePipeline(ComputePipeline&& other) noexcept
	{
		*this = std::move(other);
	}

	ComputePipeline& ComputePipeline::operator=(ComputePipeline&& other) noexcept
	{
		if (this == &other)
			return *this;
		release();
		m_owner = std::exchange(other.m_owner, nullptr);
		m_descriptorLayout = std::move(other.m_descriptorLayout);
		m_descriptorLayoutIdentity = std::exchange(other.m_descriptorLayoutIdentity, nullptr);
		m_pushConstantBytes = std::exchange(other.m_pushConstantBytes, 0u);
		m_layout = std::exchange(other.m_layout, VK_NULL_HANDLE);
		m_pipeline = std::exchange(other.m_pipeline, VK_NULL_HANDLE);
		m_error = std::move(other.m_error);
		return *this;
	}

	// -----------------------------------------------------------------------------
	// State
	// -----------------------------------------------------------------------------

	VkPipeline ComputePipeline::vkPipeline() const
	{
		return m_pipeline;
	}

	VkPipelineLayout ComputePipeline::vkLayout() const
	{
		return m_layout;
	}

	// -----------------------------------------------------------------------------
	// Descriptors
	// -----------------------------------------------------------------------------

	bool ComputePipeline::acceptsDescriptorSet(const DescriptorSet& set) const
	{
		if (!m_descriptorLayoutIdentity)
			return false;
		// Same layout object: a pointer compare. Otherwise compare the bindings
		// (identically defined layouts are compatible).
		if (set.matchesLayout(m_descriptorLayoutIdentity, nullptr))
			return true;
		const DescriptorSetLayout* layout = m_descriptorLayout.backend();
		return layout && set.matchesLayout(m_descriptorLayoutIdentity, layout->bindings());
	}

	// -----------------------------------------------------------------------------
	// Internals
	// -----------------------------------------------------------------------------

	void ComputePipeline::release()
	{
		Device* owner = std::exchange(m_owner, nullptr);
		const VkPipeline pipeline = std::exchange(m_pipeline, VK_NULL_HANDLE);
		const VkPipelineLayout layout = std::exchange(m_layout, VK_NULL_HANDLE);
		if (owner && pipeline)
			vkDestroyPipeline(owner->vkDevice(), pipeline, nullptr);
		if (owner && layout)
			vkDestroyPipelineLayout(owner->vkDevice(), layout, nullptr);
		m_descriptorLayout.reset();
		m_descriptorLayoutIdentity = nullptr;
		m_pushConstantBytes = 0;
	}

} // namespace acm::vulkan
