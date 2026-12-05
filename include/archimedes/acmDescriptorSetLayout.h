/*
 *  Created by LuckyNeko on 19/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#pragma once

#include "archimedes/acmBackend.h"
#include "archimedes/acmError.h"
#include "archimedes/acmForward.h"
#include "archimedes/acmResourceRef.h"
#include "archimedes/acmTypes.h"

#include <cstdint>
#include <vector>

namespace acm
{
	// Describes the resources a shader expects in a descriptor set (set 0): a list
	// of DescriptorBindings, each a binding index + type + stage. Both Pipeline (its
	// pipeline layout) and DescriptorSet (allocation + writes) are built from one.
	// The sampler-count convenience form builds N combined-image-sampler bindings at
	// indices 0..n-1, all fragment-stage (the common texture-sampling case).
	class DescriptorSetLayout
	{
	public:
		// Lifetime
		DescriptorSetLayout();
		DescriptorSetLayout(const acm::DescriptorSetLayout& other);
		DescriptorSetLayout& operator=(const acm::DescriptorSetLayout& other);
		DescriptorSetLayout(acm::DescriptorSetLayout&& other) noexcept;
		DescriptorSetLayout& operator=(acm::DescriptorSetLayout&& other) noexcept;
		~DescriptorSetLayout();

		// State
		void reset();
		bool valid() const;
		[[nodiscard]] acm::Error error() const;
		acm::backend::DescriptorSetLayout* backend() const;

	private:
		// Construction
		friend acm::backend::Device;
		DescriptorSetLayout(acm::ResourceRef<acm::backend::DescriptorSetLayout> resource);
		explicit DescriptorSetLayout(acm::Error error);

		acm::ResourceRef<acm::backend::DescriptorSetLayout> m_resource;
		acm::Error m_error;
	};
} // namespace acm
