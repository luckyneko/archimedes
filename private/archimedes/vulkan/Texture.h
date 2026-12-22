/*
 *  Created by LuckyNeko on 24/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#pragma once

#include "archimedes/acmError.h"
#include "archimedes/acmTypes.h"
#include "archimedes/vulkan/Memory.h"

#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>

namespace acm::vulkan
{
	class Buffer;
	class Device;

	// Move-only owned VkImage + memory allocation + image view. Upload and explicit
	// transition helpers record through Device-owned command submission paths.
	class Texture
	{
	public:
		// Lifetime
		Texture() = default;
		Texture(acm::vulkan::Device& owner, acm::Format format, acm::Extent2D extent, bool mipmapped, bool storage);
		~Texture();
		Texture(const Texture&) = delete;
		Texture& operator=(const Texture&) = delete;
		Texture(Texture&& other) noexcept;
		Texture& operator=(Texture&& other) noexcept;

		// State
		acm::vulkan::Device& owner() const { return *m_owner; }
		bool valid() const { return m_owner && m_image != VK_NULL_HANDLE && m_imageView != VK_NULL_HANDLE && m_error.ok(); }
		acm::Error error() const { return m_error; }

		// Properties
		acm::Format format() const;
		acm::Extent2D extent() const;
		uint32_t mipLevels() const;
		// Whether the image has STORAGE usage: created with TextureConfig::storage (color only).
		bool storage() const { return m_storage; }
		VkImage vkImage() const;
		VkImageView vkImageView() const;

		// Recording
		void recordCopyToBuffer(VkCommandBuffer commandBuffer, const acm::vulkan::Buffer& buffer) const;
		// `stages` is null for the layouts' assumed stages (acm::ImageLayout).
		void recordTransition(VkCommandBuffer commandBuffer, acm::ImageLayout from, acm::ImageLayout to, const acm::ShaderStage* stages) const;

		// Whether a submission has given the image contents and a layout: until then there is
		// nothing to read. Marked by what submits.
		bool written() const { return m_written.load(std::memory_order_relaxed); }
		void markWritten() const { m_written.store(true, std::memory_order_relaxed); }

		// Upload
		acm::Error upload(const void* pixels, size_t size);

		// Download
		acm::Error download(void* pixels, size_t size) const;

	private:
		// Internals
		// Why `size` bytes at `pixels` cannot be copied to or from this texture by `call`, or
		// no error.
		acm::Error pixelsError(const char* call, const void* pixels, size_t size) const;
		void release();
		static bool supportsMipGeneration(VkPhysicalDevice physicalDevice, VkFormat format);
		static uint32_t computeMipLevels(acm::Extent2D extent);
		static void transition(VkCommandBuffer commandBuffer, VkImage image, uint32_t baseMip, uint32_t levelCount, VkImageLayout oldLayout, VkImageLayout newLayout, VkAccessFlags2 sourceAccess, VkAccessFlags2 destinationAccess, VkPipelineStageFlags2 sourceStage, VkPipelineStageFlags2 destinationStage);

		acm::vulkan::Device* m_owner{nullptr};
		acm::Format m_format{acm::Format::Undefined};
		acm::Extent2D m_extent;
		uint32_t m_mipLevels{1};
		bool m_storage{false};
		mutable std::atomic<bool> m_written{false};
		VkImage m_image{VK_NULL_HANDLE};
		acm::vulkan::Allocation m_allocation;
		VkImageView m_imageView{VK_NULL_HANDLE};
		acm::Error m_error;
	};
} // namespace acm::vulkan
