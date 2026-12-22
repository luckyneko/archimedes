/*
 *  Created by LuckyNeko on 24/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#include "archimedes/vulkan/Texture.h"

#include "archimedes/acmBuffer.h"
#include "archimedes/vulkan/Buffer.h"
#include "archimedes/vulkan/Convert.h"
#include "archimedes/vulkan/Device.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>

namespace acm::vulkan
{

	// -----------------------------------------------------------------------------
	// Lifetime
	// -----------------------------------------------------------------------------

	Texture::Texture(Device& owner, acm::Format format, acm::Extent2D extent, bool mipmapped, bool storage)
	{
		if (format == acm::Format::Undefined || extent.width == 0 || extent.height == 0)
		{
			m_error = acm::Error("failed to create texture with invalid format or extent");
			return;
		}
		m_owner = &owner;
		m_format = format;
		m_extent = extent;
		const VkFormat vkFormat = toVk(format);
		const bool depth = isDepthFormat(format);
		const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
		// Mip-generation fallback: upload() builds the chain with linear blits, so a
		// format that cannot be blitted (or linearly filtered) gets a single level here
		// rather than levels that upload() could never fill. mipLevels() reports it.
		m_mipLevels = 1;
		if (mipmapped)
		{
			const uint32_t requestedLevels = computeMipLevels(extent);
			if (depth)
				owner.warn("texture: mipmapped was requested for depth format ", formatName(format), ", which upload() cannot fill; creating 1 mip level instead of ", requestedLevels);
			else if (!supportsMipGeneration(owner.vkPhysicalDevice(), vkFormat))
				owner.warn("texture: mipmapped was requested, but this device cannot blit format ", formatName(format), " with linear filtering to generate mips; creating 1 mip level instead of ", requestedLevels);
			else
				m_mipLevels = requestedLevels;
		}

		VkImageCreateInfo imageInfo = {};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.format = vkFormat;
		imageInfo.extent = {extent.width, extent.height, 1};
		imageInfo.mipLevels = m_mipLevels;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage = depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
								: (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
		m_storage = storage && !depth;
		if (m_storage)
			imageInfo.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		if (vkCreateImage(owner.vkDevice(), &imageInfo, nullptr, &m_image) != VK_SUCCESS)
		{
			m_error = acm::Error("failed to create texture image");
			return;
		}

		VkMemoryRequirements requirements;
		vkGetImageMemoryRequirements(owner.vkDevice(), m_image, &requirements);
		m_allocation = owner.allocator().allocate(requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, AllocationKind::NonLinear);
		if (!m_allocation.valid())
		{
			m_error = acm::Error("failed to allocate texture memory");
			return;
		}
		if (vkBindImageMemory(owner.vkDevice(), m_image, m_allocation.memory, m_allocation.offset) != VK_SUCCESS)
		{
			m_error = acm::Error("failed to bind texture memory");
			return;
		}

		VkImageViewCreateInfo viewInfo = {};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = m_image;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = vkFormat;
		viewInfo.subresourceRange.aspectMask = aspect;
		viewInfo.subresourceRange.levelCount = m_mipLevels;
		viewInfo.subresourceRange.layerCount = 1;
		if (vkCreateImageView(owner.vkDevice(), &viewInfo, nullptr, &m_imageView) != VK_SUCCESS)
			m_error = acm::Error("failed to create texture image view");
	}

	Texture::~Texture()
	{
		release();
	}

	Texture::Texture(Texture&& other) noexcept
	{
		*this = std::move(other);
	}

	Texture& Texture::operator=(Texture&& other) noexcept
	{
		if (this == &other)
			return *this;
		release();
		m_owner = std::exchange(other.m_owner, nullptr);
		m_format = std::exchange(other.m_format, acm::Format::Undefined);
		m_extent = std::exchange(other.m_extent, {});
		m_mipLevels = std::exchange(other.m_mipLevels, 1);
		m_storage = std::exchange(other.m_storage, false);
		m_written = other.m_written.exchange(false);
		m_image = std::exchange(other.m_image, VK_NULL_HANDLE);
		m_allocation = std::exchange(other.m_allocation, {});
		m_imageView = std::exchange(other.m_imageView, VK_NULL_HANDLE);
		m_error = std::move(other.m_error);
		return *this;
	}

	// -----------------------------------------------------------------------------
	// Properties
	// -----------------------------------------------------------------------------

	acm::Format Texture::format() const
	{
		return m_format;
	}

	acm::Extent2D Texture::extent() const
	{
		return m_extent;
	}

	uint32_t Texture::mipLevels() const
	{
		return m_mipLevels;
	}

	VkImage Texture::vkImage() const
	{
		return m_image;
	}

	VkImageView Texture::vkImageView() const
	{
		return m_imageView;
	}

	// -----------------------------------------------------------------------------
	// Recording
	// -----------------------------------------------------------------------------

	void Texture::recordCopyToBuffer(VkCommandBuffer commandBuffer, const Buffer& buffer) const
	{
		if (&owner() != &buffer.owner())
			return;
		const VkBuffer vkBuffer = buffer.vkBuffer();
		if (!vkBuffer)
			return;
		VkBufferImageCopy region = {};
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.layerCount = 1;
		region.imageExtent = {m_extent.width, m_extent.height, 1};
		vkCmdCopyImageToBuffer(commandBuffer, m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vkBuffer, 1, &region);
	}

	void Texture::recordTransition(VkCommandBuffer commandBuffer, acm::ImageLayout from, acm::ImageLayout to, const acm::ShaderStage* stages) const
	{
		const VkLayoutInfo source = stages ? toVk(from, *stages) : toVk(from);
		const VkLayoutInfo destination = stages ? toVk(to, *stages) : toVk(to);
		VkImageMemoryBarrier2 barrier = {};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		barrier.srcStageMask = source.stage;
		barrier.srcAccessMask = source.access;
		barrier.dstStageMask = destination.stage;
		barrier.dstAccessMask = destination.access;
		barrier.oldLayout = source.layout;
		barrier.newLayout = destination.layout;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = m_image;
		barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		barrier.subresourceRange.levelCount = m_mipLevels;
		barrier.subresourceRange.layerCount = 1;
		VkDependencyInfo dependency = {};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dependency.imageMemoryBarrierCount = 1;
		dependency.pImageMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2(commandBuffer, &dependency);
	}

	// -----------------------------------------------------------------------------
	// Upload
	// -----------------------------------------------------------------------------

	acm::Error Texture::upload(const void* pixels, size_t size)
	{
		// Validate before touching the GPU, so a rejected upload leaves the texture as it was.
		if (acm::Error error = pixelsError("Texture::upload", pixels, size))
			return error;

		// The constructor only allocates levels it can generate, so every level is
		// written here and none is left UNDEFINED under the all-levels view.
		const uint32_t uploadedMipLevels = m_mipLevels;
		acm::Buffer staging = owner().createBuffer(size, acm::BufferUsage::Staging);
		if (!staging.valid())
			return acm::Error("Texture::upload: failed to create staging buffer");
		if (acm::Error error = staging.write(pixels, size))
			return error;

		const VkBuffer stagingBuffer = staging.backend()->vkBuffer();
		const VkImage image = m_image;
		const acm::Extent2D textureExtent = m_extent;
		const acm::Error submitted = owner().submitOneShot([stagingBuffer, image, textureExtent, uploadedMipLevels](VkCommandBuffer commandBuffer)
														   {
			transition(commandBuffer, image, 0, uploadedMipLevels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_2_NONE, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_TRANSFER_BIT);

			VkBufferImageCopy region = {};
			region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			region.imageSubresource.layerCount = 1;
			region.imageExtent = {textureExtent.width, textureExtent.height, 1};
			vkCmdCopyBufferToImage(commandBuffer, stagingBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

			int32_t width = int32_t(textureExtent.width);
			int32_t height = int32_t(textureExtent.height);
			for (uint32_t mip = 1; mip < uploadedMipLevels; ++mip)
			{
				transition(commandBuffer, image, mip - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
				const int32_t nextWidth = width > 1 ? width / 2 : 1;
				const int32_t nextHeight = height > 1 ? height / 2 : 1;
				VkImageBlit blit = {};
				blit.srcOffsets[1] = {width, height, 1};
				blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				blit.srcSubresource.mipLevel = mip - 1;
				blit.srcSubresource.layerCount = 1;
				blit.dstOffsets[1] = {nextWidth, nextHeight, 1};
				blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				blit.dstSubresource.mipLevel = mip;
				blit.dstSubresource.layerCount = 1;
				vkCmdBlitImage(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
				transition(commandBuffer, image, mip - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_2_TRANSFER_READ_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
				width = nextWidth;
				height = nextHeight;
			}

			transition(commandBuffer, image, uploadedMipLevels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT); });
		if (!submitted)
			markWritten();
		return submitted;
	}

	// -----------------------------------------------------------------------------
	// Download
	// -----------------------------------------------------------------------------

	acm::Error Texture::download(void* pixels, size_t size) const
	{
		if (acm::Error error = pixelsError("Texture::download", pixels, size))
			return error;
		if (!written())
			return acm::Error("Texture::download: nothing has been written to the texture");
		acm::Buffer staging = owner().createBuffer(size, acm::BufferUsage::TransferDst);
		if (!staging.valid())
			return acm::Error("Texture::download: failed to create staging buffer");

		// Which stage last wrote or reads the image is not known here, so both barriers name
		// all of them.
		const acm::Error error = owner().submitOneShot([this, &staging](VkCommandBuffer commandBuffer)
													   {
			transition(commandBuffer, m_image, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
			recordCopyToBuffer(commandBuffer, *staging.backend());
			transition(commandBuffer, m_image, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_2_NONE, VK_ACCESS_2_SHADER_READ_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT); });
		if (error)
			return error;
		const void* mapped = staging.map();
		if (!mapped)
			return acm::Error("Texture::download: failed to map staging buffer");
		std::memcpy(pixels, mapped, size);
		staging.unmap();
		return {};
	}

	// -----------------------------------------------------------------------------
	// Internals
	// -----------------------------------------------------------------------------

	acm::Error Texture::pixelsError(const char* call, const void* pixels, size_t size) const
	{
		if (isDepthFormat(m_format))
			return acm::Error(std::string(call) + ": depth textures are not supported");
		if (!pixels)
			return acm::Error(std::string(call) + ": pixels is null");
		const size_t expected = size_t(m_extent.width) * m_extent.height * bytesPerPixel(m_format);
		if (size != expected)
			return acm::Error(std::string(call) + ": size is " + std::to_string(size) + " bytes, but the texture's extent and format need " + std::to_string(expected));
		return {};
	}

	void Texture::release()
	{
		Device* owner = std::exchange(m_owner, nullptr);
		const VkImageView imageView = std::exchange(m_imageView, VK_NULL_HANDLE);
		const VkImage image = std::exchange(m_image, VK_NULL_HANDLE);
		const Allocation allocation = std::exchange(m_allocation, {});
		m_format = acm::Format::Undefined;
		m_extent = {};
		m_mipLevels = 1;
		m_storage = false;
		m_written = false;
		if (!owner)
			return;
		if (imageView)
			vkDestroyImageView(owner->vkDevice(), imageView, nullptr);
		if (image)
			vkDestroyImage(owner->vkDevice(), image, nullptr);
		if (allocation.valid())
			owner->allocator().free(allocation);
	}

	bool Texture::supportsMipGeneration(VkPhysicalDevice physicalDevice, VkFormat format)
	{
		// upload() blits each level from the one above with VK_FILTER_LINEAR, which needs
		// blit source + destination support and linear filtering on optimal tiling.
		VkFormatProperties2 properties = {};
		properties.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
		vkGetPhysicalDeviceFormatProperties2(physicalDevice, format, &properties);
		constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
		return (properties.formatProperties.optimalTilingFeatures & required) == required;
	}

	uint32_t Texture::computeMipLevels(acm::Extent2D extent)
	{
		uint32_t levels = 1;
		uint32_t dimension = std::max(extent.width, extent.height);
		while (dimension > 1)
		{
			dimension >>= 1;
			++levels;
		}
		return levels;
	}

	void Texture::transition(VkCommandBuffer commandBuffer, VkImage image, uint32_t baseMip, uint32_t levelCount, VkImageLayout oldLayout, VkImageLayout newLayout, VkAccessFlags2 sourceAccess, VkAccessFlags2 destinationAccess, VkPipelineStageFlags2 sourceStage, VkPipelineStageFlags2 destinationStage)
	{
		VkImageMemoryBarrier2 barrier = {};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		barrier.srcStageMask = sourceStage;
		barrier.srcAccessMask = sourceAccess;
		barrier.dstStageMask = destinationStage;
		barrier.dstAccessMask = destinationAccess;
		barrier.oldLayout = oldLayout;
		barrier.newLayout = newLayout;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = image;
		barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		barrier.subresourceRange.baseMipLevel = baseMip;
		barrier.subresourceRange.levelCount = levelCount;
		barrier.subresourceRange.layerCount = 1;
		VkDependencyInfo dependency = {};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dependency.imageMemoryBarrierCount = 1;
		dependency.pImageMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2(commandBuffer, &dependency);
	}

} // namespace acm::vulkan
