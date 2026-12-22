/*
 *  Created by LuckyNeko on 22/12/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#include "archimedes/vulkan/Device.h"
#include "test_spirv.h"
#include "vk_test_helpers.h"

#include <archimedes/archimedes.h>

#include <catch2/catch_all.hpp>
#include <cstddef>
#include <cstdint>

// What a device collection frees: a dropped resource and everything only it held, and
// nothing a later submission may use.
//
// The allocator gives a resource larger than its blocks a block of its own, which the next
// such resource reuses once the first is gone, so the block count says whether the first
// still lives.
namespace acmtest
{
	constexpr size_t LargeBuffer = size_t(65) << 20;
	constexpr acm::Extent2D LargeImage{4200, 4200}; // 67 MiB at four bytes a texel

	struct Compute
	{
		acm::DescriptorSetLayout layout;
		acm::ComputePipeline pipeline;
	};

	inline Compute createCompute(acm::Device& device)
	{
		Compute compute;
		compute.layout = device.createDescriptorSetLayout({{0, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute}});
		compute.pipeline = device.createComputePipeline(device.createShader(computeFillSpirv()), compute.layout);
		REQUIRE(compute.pipeline.valid());
		return compute;
	}

	// Records a dispatch over a large buffer of its own, which afterwards only the descriptor
	// set holds, which only the recording holds.
	inline void recordLargeDispatch(acm::Device& device, const Compute& compute, acm::CommandBuffer& cmd)
	{
		acm::DescriptorSet set = device.createDescriptorSet(compute.layout);
		REQUIRE_FALSE(set.setBuffer(0, device.createBuffer(LargeBuffer, acm::BufferUsage::Storage)));
		cmd.bindComputePipeline(compute.pipeline);
		cmd.bindComputeDescriptorSet(compute.pipeline, set);
		cmd.dispatch(4);
		REQUIRE_FALSE(cmd.error());
	}

	inline size_t blocksWithAnotherBuffer(acm::Device& device)
	{
		const acm::Buffer another = device.createBuffer(LargeBuffer, acm::BufferUsage::Storage);
		REQUIRE(another.valid());
		return device.memoryBlockCount();
	}
} // namespace acmtest

TEST_CASE("one wait frees a dropped command buffer and all that only it held", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());
	acm::CommandPool pool = device.createCommandPool();
	acm::CommandBuffer cmd = pool.allocate();
	REQUIRE_FALSE(cmd.begin());

	SECTION("a descriptor set, and the buffer it names")
	{
		const acmtest::Compute compute = acmtest::createCompute(device);
		acmtest::recordLargeDispatch(device, compute, cmd);
		REQUIRE_FALSE(cmd.end());
		REQUIRE_FALSE(device.submitSync(cmd));
		const size_t blocks = device.memoryBlockCount();

		cmd.reset();
		device.waitIdle();
		CHECK(acmtest::blocksWithAnotherBuffer(device) == blocks);
	}
	SECTION("a render target, and the texture it draws into")
	{
		{
			const acm::Texture texture = device.createTexture(acm::Format::R8G8B8A8_Unorm, acmtest::LargeImage);
			const acm::RenderTarget target = device.createRenderTarget(texture, acm::RenderTargetConfig{});
			REQUIRE(target.valid());
			REQUIRE_FALSE(cmd.beginRendering(target));
			REQUIRE_FALSE(cmd.endRendering());
		}
		REQUIRE_FALSE(cmd.end());
		REQUIRE_FALSE(device.submitSync(cmd));
		const size_t blocks = device.memoryBlockCount();

		cmd.reset();
		device.waitIdle();
		const acm::Texture another = device.createTexture(acm::Format::R8G8B8A8_Unorm, acmtest::LargeImage);
		REQUIRE(another.valid());
		CHECK(device.memoryBlockCount() == blocks);
	}
}

// The longest chains start at a renderer, whose destructor waits for the device from inside
// the collection that runs it, as its swapchain's then does.
TEST_CASE("one wait frees a dropped renderer and all that only it held", "[acm][gpu]")
{
	acmtest::HeadlessStack s;
	if (!acmtest::buildHeadlessStack(s))
		return;
	const acmtest::Compute compute = acmtest::createCompute(s.device);
	acm::Renderer renderer = s.device.createRenderer(s.swapChain);
	REQUIRE(renderer.valid());
	REQUIRE_FALSE(renderer.render(
		[&](acm::CommandBuffer& cmd, uint32_t)
		{ acmtest::recordLargeDispatch(s.device, compute, cmd); },
		{}));
	const size_t blocks = s.device.memoryBlockCount();
	const acm::RenderTarget target = s.swapChain.renderTarget(0);
	REQUIRE(target.valid());

	s.swapChain.reset();
	renderer.reset();
	s.device.waitIdle();
	CHECK_FALSE(target.valid());								 // by way of the swapchain
	CHECK(acmtest::blocksWithAnotherBuffer(s.device) == blocks); // command buffer, set, buffer
}

// Freed with its owner is not freed because of it: what the owner lets go of waits for every
// submission made before that, since any of them may use it, whatever the owner waited for.
TEST_CASE("what a destroyed resource held still waits for a later submission", "[acm][gpu]")
{
	acmtest::HeadlessStack s;
	if (!acmtest::buildHeadlessStack(s))
		return;
	acm::Renderer renderer = s.device.createRenderer(s.swapChain);
	REQUIRE(renderer.valid());
	const acmtest::Compute compute = acmtest::createCompute(s.device);
	acm::CommandPool pool = s.device.createCommandPool();
	acm::CommandBuffer cmd = pool.allocate();
	REQUIRE_FALSE(cmd.begin());
	acmtest::recordLargeDispatch(s.device, compute, cmd);
	REQUIRE_FALSE(cmd.end());
	REQUIRE_FALSE(s.device.submitSync(cmd));
	const size_t blocks = s.device.memoryBlockCount();
	acm::backend::Device& backend = *s.device.backend();
	const uint64_t used = backend.waitIdle();

	// The command buffer waits for the submission that used it; a frame then follows, which
	// collects nothing, being its slot's first.
	cmd.reset();
	backend.collectGarbage(used - 1);
	REQUIRE_FALSE(renderer.render({}, {}));

	// That submission being done frees the command buffer, but the frame may be running.
	backend.collectGarbage(used);
	CHECK(acmtest::blocksWithAnotherBuffer(s.device) == blocks + 1);

	s.device.waitIdle();
	const acm::Buffer first = s.device.createBuffer(acmtest::LargeBuffer, acm::BufferUsage::Storage);
	const acm::Buffer second = s.device.createBuffer(acmtest::LargeBuffer, acm::BufferUsage::Storage);
	REQUIRE(second.valid());
	CHECK(s.device.memoryBlockCount() == blocks + 1);
}
