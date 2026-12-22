/*
 *  Created by LuckyNeko on 22/11/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#include "test_spirv.h"
#include "vk_test_helpers.h"

#include <archimedes/archimedes.h>

#include <array>
#include <catch2/catch_all.hpp>
#include <cstdint>
#include <string>
#include <vector>

// Integration: every CommandBuffer recording call that rejects its input records a sticky
// error. The first rejected call since begin() is the one error() reports; each call still
// returns its own error. begin() clears it, so a later good recording is clean and renders.
// Surface-free except the stale-target case, which needs a headless swapchain.

namespace
{
	constexpr uint32_t kSize = 32;

	// The resources a recording needs, all on one device, so each check can pass one bad
	// argument next to otherwise good ones.
	struct Scene
	{
		acm::Texture color;
		acm::RenderTarget target;
		acm::Pipeline pipeline;		  // no descriptor layout
		acm::Pipeline layoutPipeline; // descriptor layout: one fragment uniform at binding 0
		acm::DescriptorSetLayout layout;
		acm::DescriptorSet set;
		acm::Buffer uniform;
		acm::Buffer readback;
		acm::Buffer storage;
		acm::DescriptorSetLayout computeLayout;
		acm::DescriptorSet computeSet;
		acm::ComputePipeline compute;
		acm::CommandPool pool;
	};

	Scene buildScene(acm::Device& device)
	{
		const acm::Extent2D extent{kSize, kSize};
		Scene s;
		s.color = device.createTexture(acm::Format::B8G8R8A8_Unorm, extent);
		s.target = device.createRenderTarget(s.color, acm::RenderTargetConfig{acm::RenderTargetFinish::CopySrc});
		REQUIRE(s.target.valid());
		const acm::PipelineShaders triangle{device.createShader(acmtest::triangleVertSpirv()), device.createShader(acmtest::triangleFragSpirv())};
		s.pipeline = device.createPipeline(triangle, s.target);
		REQUIRE(s.pipeline.valid());

		s.layout = device.createDescriptorSetLayout({{0, acm::DescriptorType::UniformBuffer, acm::ShaderStage::Fragment}});
		REQUIRE(s.layout.valid());
		acm::PipelineConfig config;
		config.descriptorLayout = s.layout;
		s.layoutPipeline = device.createPipeline(acm::PipelineShaders{device.createShader(acmtest::triangleVertSpirv()), device.createShader(acmtest::colorUniformFragSpirv())}, s.target, config);
		REQUIRE(s.layoutPipeline.valid());
		const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
		s.uniform = device.createBuffer(sizeof(red), acm::BufferUsage::Uniform);
		REQUIRE_FALSE(s.uniform.write(red, sizeof(red)));
		s.set = device.createDescriptorSet(s.layout);
		REQUIRE(s.set.valid());
		REQUIRE_FALSE(s.set.setBuffer(0, s.uniform));

		s.readback = device.createBuffer(size_t(kSize) * kSize * 4, acm::BufferUsage::TransferDst);
		REQUIRE(s.readback.valid());

		s.storage = device.createBuffer(256 * sizeof(uint32_t), acm::BufferUsage::Storage);
		REQUIRE(s.storage.valid());
		s.computeLayout = device.createDescriptorSetLayout({{0, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute}});
		s.computeSet = device.createDescriptorSet(s.computeLayout);
		REQUIRE(s.computeSet.valid());
		REQUIRE_FALSE(s.computeSet.setBuffer(0, s.storage));
		s.compute = device.createComputePipeline(device.createShader(acmtest::computeFillSpirv()), s.computeLayout);
		REQUIRE(s.compute.valid());

		s.pool = device.createCommandPool();
		REQUIRE(s.pool.valid());
		return s;
	}

	// Renders the red triangle and reads the center back: proof a recording after a failed
	// one is clean and actually executes.
	void requireCleanRedFrame(acm::Device& device, Scene& s, acm::CommandBuffer& cmd)
	{
		REQUIRE_FALSE(cmd.begin());
		REQUIRE_FALSE(cmd.error());
		REQUIRE_FALSE(cmd.beginRendering(s.target));
		cmd.setViewportAndScissor({kSize, kSize});
		REQUIRE_FALSE(cmd.bindPipeline(s.pipeline));
		REQUIRE_FALSE(cmd.draw(3));
		cmd.endRendering();
		cmd.copyTextureToBuffer(s.color, s.readback);
		REQUIRE_FALSE(cmd.error());
		REQUIRE_FALSE(cmd.end());
		REQUIRE_FALSE(device.submitSync(cmd));

		const auto* px = static_cast<const uint8_t*>(s.readback.map());
		REQUIRE(px != nullptr);
		const size_t center = (size_t(kSize / 2) * kSize + kSize / 2) * 4;
		const uint8_t b = px[center + 0], g = px[center + 1], r = px[center + 2];
		s.readback.unmap();
		REQUIRE(r > 200);
		REQUIRE(g < 60);
		REQUIRE(b < 60);
	}

	// One rejected recording call: `record` runs after begin() (inside a rendering scope over
	// the scene's target when `inScope`), must leave a sticky error mentioning `expected`,
	// and the next begin() must start clean.
	template <typename Record>
	void requireRejected(Scene& s, acm::CommandBuffer& cmd, bool inScope, const std::string& expected, Record&& record)
	{
		REQUIRE_FALSE(cmd.begin());
		if (inScope)
		{
			REQUIRE_FALSE(cmd.beginRendering(s.target));
			cmd.setViewportAndScissor({kSize, kSize});
		}
		REQUIRE_FALSE(cmd.error());
		record(cmd);
		REQUIRE(cmd.error());
		CHECK_THAT(cmd.error().message(), Catch::Matchers::ContainsSubstring(expected));
		if (inScope)
			cmd.endRendering();
		REQUIRE_FALSE(cmd.end());
		REQUIRE_FALSE(cmd.begin());
		REQUIRE_FALSE(cmd.error());
		REQUIRE_FALSE(cmd.end());
	}
} // namespace

TEST_CASE("recording calls reject invalid arguments with a sticky error", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	Scene s = buildScene(device);
	acm::CommandBuffer cmd = s.pool.allocate();
	REQUIRE(cmd.valid());

	SECTION("graphics binds")
	{
		requireRejected(s, cmd, true, "descriptor set", [&](acm::CommandBuffer& c)
						{ c.bindDescriptorSet(s.layoutPipeline, acm::DescriptorSet{}); });
		requireRejected(s, cmd, true, "pipeline", [&](acm::CommandBuffer& c)
						{ c.bindDescriptorSet(acm::Pipeline{}, s.set); });
		requireRejected(s, cmd, true, "descriptor set", [&](acm::CommandBuffer& c)
						{ c.bindDescriptorSet(s.layoutPipeline, acm::DescriptorSet{}, 0); });
		// The plain pipeline has no descriptor layout, so no set can be bound against it.
		requireRejected(s, cmd, true, "descriptor layout", [&](acm::CommandBuffer& c)
						{ c.bindDescriptorSet(s.pipeline, s.set); });
		// The set has no dynamic uniform, so a dynamic offset has nothing to apply to.
		requireRejected(s, cmd, true, "dynamic", [&](acm::CommandBuffer& c)
						{ c.bindDescriptorSet(s.layoutPipeline, s.set, 0); });
		requireRejected(s, cmd, true, "vertex buffer", [&](acm::CommandBuffer& c)
						{ c.bindVertexBuffer(acm::Buffer{}); });
		requireRejected(s, cmd, true, "index buffer", [&](acm::CommandBuffer& c)
						{ c.bindIndexBuffer(acm::Buffer{}); });
		requireRejected(s, cmd, true, "extent", [&](acm::CommandBuffer& c)
						{ c.setViewportAndScissor({0, 0}); });
	}

	SECTION("rendering scope")
	{
		requireRejected(s, cmd, false, "rendering scope", [&](acm::CommandBuffer& c)
						{ c.endRendering(); });
		// Transfers and barriers belong outside dynamic rendering.
		requireRejected(s, cmd, true, "rendering scope", [&](acm::CommandBuffer& c)
						{ c.bufferBarrier(s.storage, acm::ShaderStage::Compute, acm::ShaderStage::Fragment); });
		requireRejected(s, cmd, true, "rendering scope", [&](acm::CommandBuffer& c)
						{ c.fillBuffer(s.storage, 0, acm::ShaderStage::Compute); });
		requireRejected(s, cmd, true, "rendering scope", [&](acm::CommandBuffer& c)
						{ c.dispatch(1); });
	}

	SECTION("transfer and synchronization")
	{
		requireRejected(s, cmd, false, "texture", [&](acm::CommandBuffer& c)
						{ c.copyTextureToBuffer(acm::Texture{}, s.readback); });
		requireRejected(s, cmd, false, "buffer", [&](acm::CommandBuffer& c)
						{ c.copyTextureToBuffer(s.color, acm::Buffer{}); });
		// 32x32 BGRA8 needs 4096 bytes.
		acm::Buffer small = device.createBuffer(16, acm::BufferUsage::TransferDst);
		REQUIRE(small.valid());
		requireRejected(s, cmd, false, "too small", [&](acm::CommandBuffer& c)
						{ c.copyTextureToBuffer(s.color, small); });
		requireRejected(s, cmd, false, "buffer", [&](acm::CommandBuffer& c)
						{ c.bufferBarrier(acm::Buffer{}, acm::ShaderStage::Compute, acm::ShaderStage::Vertex); });
		requireRejected(s, cmd, false, "stage", [&](acm::CommandBuffer& c)
						{ c.bufferBarrier(s.storage, acm::ShaderStage(0), acm::ShaderStage::Vertex); });
		requireRejected(s, cmd, false, "buffer", [&](acm::CommandBuffer& c)
						{ c.fillBuffer(acm::Buffer{}, 0, acm::ShaderStage::Compute); });
		requireRejected(s, cmd, false, "stages", [&](acm::CommandBuffer& c)
						{ c.fillBuffer(s.storage, 0, acm::ShaderStage(0)); });
		// A fill writes whole words.
		acm::Buffer partWord = device.createBuffer(6, acm::BufferUsage::Storage);
		REQUIRE(partWord.valid());
		requireRejected(s, cmd, false, "multiple of 4", [&](acm::CommandBuffer& c)
						{ c.fillBuffer(partWord, 0, acm::ShaderStage::Compute); });
		requireRejected(s, cmd, false, "texture", [&](acm::CommandBuffer& c)
						{ c.transitionImage(acm::Texture{}, acm::ImageLayout::Undefined, acm::ImageLayout::General); });
		requireRejected(s, cmd, false, "Undefined", [&](acm::CommandBuffer& c)
						{ c.transitionImage(s.color, acm::ImageLayout::General, acm::ImageLayout::Undefined); });
		requireRejected(s, cmd, false, "stages", [&](acm::CommandBuffer& c)
						{ c.transitionImage(s.color, acm::ImageLayout::Undefined, acm::ImageLayout::General, acm::ShaderStage(0)); });
	}

	SECTION("buffer usage")
	{
		// Judged by the Vulkan usage flags each BufferUsage maps to.
		requireRejected(s, cmd, true, "BufferUsage::Vertex", [&](acm::CommandBuffer& c)
						{ c.bindVertexBuffer(s.uniform); });
		requireRejected(s, cmd, true, "BufferUsage::Index", [&](acm::CommandBuffer& c)
						{ c.bindIndexBuffer(s.storage); });
		requireRejected(s, cmd, true, "BufferUsage::Index", [&](acm::CommandBuffer& c)
						{ c.bindIndexBuffer(s.readback); });
		// A texture is not copied into a Storage (or Uniform) buffer; 4096 bytes of Storage
		// would be large enough, so the usage is what fails.
		acm::Buffer bigStorage = device.createBuffer(size_t(kSize) * kSize * 4, acm::BufferUsage::Storage);
		REQUIRE(bigStorage.valid());
		requireRejected(s, cmd, false, "transfer destination", [&](acm::CommandBuffer& c)
						{ c.copyTextureToBuffer(s.color, bigStorage); });
		// Only a Storage buffer is filled: a fill is ordered against shaders, not against what
		// else reads the others.
		requireRejected(s, cmd, false, "BufferUsage::Uniform", [&](acm::CommandBuffer& c)
						{ c.fillBuffer(s.uniform, 0, acm::ShaderStage::Fragment); });
		requireRejected(s, cmd, false, "BufferUsage::TransferDst", [&](acm::CommandBuffer& c)
						{ c.fillBuffer(s.readback, 0, acm::ShaderStage::Compute); });

		// What a usage does map to is accepted: vertex and index buffers are transfer
		// destinations too, since their writes are staged.
		const size_t bytes = size_t(kSize) * kSize * 4;
		acm::Buffer vertices = device.createBuffer(bytes, acm::BufferUsage::Vertex);
		acm::Buffer indices = device.createBuffer(bytes, acm::BufferUsage::Index);
		REQUIRE(vertices.valid());
		REQUIRE(indices.valid());
		REQUIRE_FALSE(cmd.begin());
		REQUIRE_FALSE(cmd.bindVertexBuffer(vertices));
		REQUIRE_FALSE(cmd.bindIndexBuffer(indices));
		REQUIRE_FALSE(cmd.copyTextureToBuffer(s.color, vertices));
		REQUIRE_FALSE(cmd.copyTextureToBuffer(s.color, indices));
		REQUIRE_FALSE(cmd.error());
		REQUIRE_FALSE(cmd.end());
	}

	SECTION("compute")
	{
		requireRejected(s, cmd, false, "compute pipeline", [&](acm::CommandBuffer& c)
						{ c.bindComputePipeline(acm::ComputePipeline{}); });
		requireRejected(s, cmd, false, "compute pipeline", [&](acm::CommandBuffer& c)
						{ c.bindComputeDescriptorSet(acm::ComputePipeline{}, s.computeSet); });
		requireRejected(s, cmd, false, "descriptor set", [&](acm::CommandBuffer& c)
						{ c.bindComputeDescriptorSet(s.compute, acm::DescriptorSet{}); });
		requireRejected(s, cmd, false, "compute pipeline", [&](acm::CommandBuffer& c)
						{ c.dispatch(1); });

		// The workgroup count the device's limits report is the one a dispatch is held to: one
		// more along an axis is refused, naming that limit, and the limit itself records.
		const std::array<uint32_t, 3>& most = device.deviceInfo().limits.maxComputeWorkGroupCount;
		const std::string limit = "maxComputeWorkGroupCount (" + std::to_string(most[0]) + ", " + std::to_string(most[1]) + ", " + std::to_string(most[2]) + ")";
		for (size_t axis = 0; axis < 3; ++axis)
		{
			if (most[axis] == UINT32_MAX)
				continue;
			std::array<uint32_t, 3> groups{1, 1, 1};
			groups[axis] = most[axis] + 1;
			requireRejected(s, cmd, false, limit, [&](acm::CommandBuffer& c)
							{
								REQUIRE_FALSE(c.bindComputePipeline(s.compute));
								REQUIRE_FALSE(c.bindComputeDescriptorSet(s.compute, s.computeSet));
								CHECK(c.dispatch(groups[0], groups[1], groups[2])); });
		}
		REQUIRE_FALSE(cmd.begin());
		REQUIRE_FALSE(cmd.bindComputePipeline(s.compute));
		REQUIRE_FALSE(cmd.bindComputeDescriptorSet(s.compute, s.computeSet));
		REQUIRE_FALSE(cmd.dispatch(most[0], 1, 1));
		REQUIRE_FALSE(cmd.end());
	}

	SECTION("compute descriptor layout")
	{
		// The set must come from the pipeline's layout or one with identical bindings:
		// a different type, or the same type for another stage, does not match.
		requireRejected(s, cmd, false, "descriptor layout", [&](acm::CommandBuffer& c)
						{ c.bindComputeDescriptorSet(s.compute, s.set); });
		acm::DescriptorSetLayout fragmentLayout = device.createDescriptorSetLayout({{0, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Fragment}});
		acm::DescriptorSet fragmentSet = device.createDescriptorSet(fragmentLayout);
		REQUIRE(fragmentSet.valid());
		REQUIRE_FALSE(fragmentSet.setBuffer(0, s.storage));
		requireRejected(s, cmd, false, "descriptor layout", [&](acm::CommandBuffer& c)
						{ c.bindComputeDescriptorSet(s.compute, fragmentSet); });

		// An identically defined layout is compatible.
		acm::DescriptorSetLayout twinLayout = device.createDescriptorSetLayout({{0, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute}});
		acm::DescriptorSet twinSet = device.createDescriptorSet(twinLayout);
		REQUIRE(twinSet.valid());
		REQUIRE_FALSE(twinSet.setBuffer(0, s.storage));
		REQUIRE_FALSE(cmd.begin());
		REQUIRE_FALSE(cmd.bindComputePipeline(s.compute));
		REQUIRE_FALSE(cmd.bindComputeDescriptorSet(s.compute, twinSet));
		REQUIRE_FALSE(cmd.bindComputeDescriptorSet(s.compute, s.computeSet));
		REQUIRE_FALSE(cmd.error());
		REQUIRE_FALSE(cmd.end());
	}

	SECTION("push constants")
	{
		// A pipeline that declared none takes none, inside a rendering scope or out of one.
		const uint32_t words[6] = {1, 2, 3, 4, 5, 6};
		requireRejected(s, cmd, true, "without push constants", [&](acm::CommandBuffer& c)
						{ c.pushConstants(s.pipeline, words, 4); });
		requireRejected(s, cmd, false, "without push constants", [&](acm::CommandBuffer& c)
						{ c.pushConstants(s.compute, words, 4); });
		requireRejected(s, cmd, true, "invalid graphics pipeline", [&](acm::CommandBuffer& c)
						{ c.pushConstants(acm::Pipeline{}, words, 4); });
		requireRejected(s, cmd, false, "invalid compute pipeline", [&](acm::CommandBuffer& c)
						{ c.pushConstants(acm::ComputePipeline{}, words, 4); });

		// One that declared 8 bytes takes whole words of real data, and no more than 8.
		acm::ComputePipelineConfig config;
		config.pushConstantBytes = 8;
		acm::ComputePipeline pushing = device.createComputePipeline(device.createShader(acmtest::pushFillSpirv()), s.computeLayout, config);
		REQUIRE(pushing.valid());
		requireRejected(s, cmd, false, "exceed the 8", [&](acm::CommandBuffer& c)
						{ c.pushConstants(pushing, words, 12); });
		requireRejected(s, cmd, false, "multiple of 4", [&](acm::CommandBuffer& c)
						{ c.pushConstants(pushing, words, 6); });
		requireRejected(s, cmd, false, "multiple of 4", [&](acm::CommandBuffer& c)
						{ c.pushConstants(pushing, words, 0); });
		requireRejected(s, cmd, false, "non-null", [&](acm::CommandBuffer& c)
						{ c.pushConstants(pushing, nullptr, 8); });

		// A graphics pipeline's pushes are held to what it declared in the same way.
		acm::PipelineConfig drawingConfig;
		drawingConfig.pushConstantBytes = 20;
		acm::Pipeline drawing = device.createPipeline(acm::PipelineShaders{device.createShader(acmtest::pushQuadVertSpirv()), device.createShader(acmtest::pushColourFragSpirv())}, s.target, drawingConfig);
		REQUIRE(drawing.valid());
		requireRejected(s, cmd, true, "exceed the 20", [&](acm::CommandBuffer& c)
						{ c.pushConstants(drawing, words, 24); });
		requireRejected(s, cmd, true, "multiple of 4", [&](acm::CommandBuffer& c)
						{ c.pushConstants(drawing, words, 10); });
		requireRejected(s, cmd, true, "non-null", [&](acm::CommandBuffer& c)
						{ c.pushConstants(drawing, nullptr, 20); });

		// A draw or a dispatch is refused until every byte its pipeline declared has been
		// pushed: none of them, then some. The count starts again at each begin().
		requireRejected(s, cmd, true, "20 bytes of push constants and 0 have been pushed", [&](acm::CommandBuffer& c)
						{
							c.bindPipeline(drawing);
							c.draw(6); });
		requireRejected(s, cmd, true, "20 bytes of push constants and 8 have been pushed", [&](acm::CommandBuffer& c)
						{
							c.bindPipeline(drawing);
							c.pushConstants(drawing, words, 8);
							c.drawIndexed(6); });
		requireRejected(s, cmd, false, "8 bytes of push constants and 4 have been pushed", [&](acm::CommandBuffer& c)
						{
							c.bindComputePipeline(pushing);
							c.bindComputeDescriptorSet(pushing, s.computeSet);
							c.pushConstants(pushing, words, 4);
							c.dispatch(1); });

		// Pushed in full, through either pipeline, they serve both.
		REQUIRE_FALSE(cmd.begin());
		REQUIRE_FALSE(cmd.pushConstants(pushing, words, 4));
		REQUIRE_FALSE(cmd.pushConstants(pushing, words, 8));
		REQUIRE_FALSE(cmd.bindComputePipeline(pushing));
		REQUIRE_FALSE(cmd.bindComputeDescriptorSet(pushing, s.computeSet));
		REQUIRE_FALSE(cmd.dispatch(1));
		REQUIRE_FALSE(cmd.pushConstants(drawing, words, 20));
		REQUIRE_FALSE(cmd.beginRendering(s.target));
		cmd.setViewportAndScissor({kSize, kSize});
		REQUIRE_FALSE(cmd.bindPipeline(drawing));
		REQUIRE_FALSE(cmd.draw(6));
		REQUIRE_FALSE(cmd.endRendering());
		REQUIRE_FALSE(cmd.end());
	}

	SECTION("recording outside begin/end")
	{
		REQUIRE_FALSE(cmd.begin());
		REQUIRE_FALSE(cmd.end());
		cmd.bindVertexBuffer(s.uniform); // after end(): the buffer is no longer recording
		REQUIRE(cmd.error());
		CHECK_THAT(cmd.error().message(), Catch::Matchers::ContainsSubstring("not recording"));
	}

	requireCleanRedFrame(device, s, cmd);
}

TEST_CASE("the first recording error wins and copies share it", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	Scene s = buildScene(device);
	acm::CommandBuffer cmd = s.pool.allocate();
	REQUIRE(cmd.valid());

	REQUIRE_FALSE(cmd.begin());
	REQUIRE_FALSE(cmd.beginRendering(s.target));
	cmd.bindVertexBuffer(acm::Buffer{});
	const acm::Error first = cmd.error();
	REQUIRE(first);

	// A later failure returns its own error but does not replace the first.
	const acm::Error later = cmd.draw(3); // no pipeline bound
	REQUIRE(later);
	REQUIRE(later.message() != first.message());
	REQUIRE(cmd.error().message() == first.message());

	// The error lives with the command buffer, not the wrapper: a copy sees it, and a
	// failure recorded through the copy is visible through the original.
	acm::CommandBuffer copy = cmd;
	REQUIRE(copy.error().message() == first.message());
	cmd.endRendering();
	REQUIRE_FALSE(cmd.end());
	REQUIRE_FALSE(copy.begin());
	REQUIRE_FALSE(cmd.error());
	copy.bindIndexBuffer(acm::Buffer{});
	REQUIRE(cmd.error());
	REQUIRE_FALSE(copy.end());

	// An invalid wrapper reports its own error from every call.
	acm::CommandBuffer invalid;
	invalid.bindVertexBuffer(s.uniform);
	REQUIRE(invalid.error());
	REQUIRE(invalid.begin());

	requireCleanRedFrame(device, s, cmd);
}

TEST_CASE("recording rejects resources owned by another device", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	acm::Device other = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());
	REQUIRE(other.valid());

	Scene s = buildScene(device);
	Scene o = buildScene(other);
	acm::CommandBuffer cmd = s.pool.allocate();
	REQUIRE(cmd.valid());

	requireRejected(s, cmd, true, "another device", [&](acm::CommandBuffer& c)
					{ c.bindDescriptorSet(s.layoutPipeline, o.set); });
	requireRejected(s, cmd, true, "another device", [&](acm::CommandBuffer& c)
					{ c.bindDescriptorSet(o.layoutPipeline, s.set); });
	requireRejected(s, cmd, true, "another device", [&](acm::CommandBuffer& c)
					{ c.bindVertexBuffer(o.uniform); });
	requireRejected(s, cmd, true, "another device", [&](acm::CommandBuffer& c)
					{ c.bindIndexBuffer(o.uniform); });
	requireRejected(s, cmd, false, "another device", [&](acm::CommandBuffer& c)
					{ c.copyTextureToBuffer(o.color, s.readback); });
	requireRejected(s, cmd, false, "another device", [&](acm::CommandBuffer& c)
					{ c.bufferBarrier(o.storage, acm::ShaderStage::Compute, acm::ShaderStage::Vertex); });
	requireRejected(s, cmd, false, "another device", [&](acm::CommandBuffer& c)
					{ c.fillBuffer(o.storage, 0, acm::ShaderStage::Compute); });
	requireRejected(s, cmd, false, "another device", [&](acm::CommandBuffer& c)
					{ c.transitionImage(o.color, acm::ImageLayout::Undefined, acm::ImageLayout::General); });
	requireRejected(s, cmd, false, "another device", [&](acm::CommandBuffer& c)
					{ c.bindComputePipeline(o.compute); });
	requireRejected(s, cmd, false, "another device", [&](acm::CommandBuffer& c)
					{ c.bindComputeDescriptorSet(s.compute, o.computeSet); });
	const uint32_t words[2] = {1, 2};
	requireRejected(s, cmd, true, "another device", [&](acm::CommandBuffer& c)
					{ c.pushConstants(o.pipeline, words, sizeof(words)); });
	requireRejected(s, cmd, false, "another device", [&](acm::CommandBuffer& c)
					{ c.pushConstants(o.compute, words, sizeof(words)); });

	requireCleanRedFrame(device, s, cmd);
}

TEST_CASE("submitSync reports a failed recording and does not submit it", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	Scene s = buildScene(device);
	const std::vector<uint32_t> zeros(256, 0);
	REQUIRE_FALSE(s.storage.write(zeros.data(), zeros.size() * sizeof(uint32_t)));

	// A valid dispatch followed by a rejected barrier: the whole recording is refused.
	const acm::Error error = device.submitSync([&](acm::CommandBuffer& cmd)
											   {
												   cmd.bindComputePipeline(s.compute);
												   cmd.bindComputeDescriptorSet(s.compute, s.computeSet);
												   cmd.dispatch(4);
												   cmd.bufferBarrier(acm::Buffer{}, acm::ShaderStage::Compute, acm::ShaderStage::Vertex); });
	REQUIRE(error);
	CHECK_THAT(error.message(), Catch::Matchers::ContainsSubstring("buffer"));
	const auto* values = static_cast<const uint32_t*>(s.storage.map());
	REQUIRE(values != nullptr);
	REQUIRE(values[1] == 0u); // the dispatch never ran
	s.storage.unmap();

	// The same work without the bad barrier runs.
	REQUIRE_FALSE(device.submitSync([&](acm::CommandBuffer& cmd)
									{
										cmd.bindComputePipeline(s.compute);
										cmd.bindComputeDescriptorSet(s.compute, s.computeSet);
										cmd.dispatch(4); }));
	values = static_cast<const uint32_t*>(s.storage.map());
	REQUIRE(values != nullptr);
	REQUIRE(values[1] == 3u);
	s.storage.unmap();
}

TEST_CASE("beginRendering rejects a target retired by swapchain recreation", "[acm][gpu]")
{
	acmtest::HeadlessStack stack;
	if (!acmtest::buildHeadlessStack(stack))
		return;

	acm::RenderTarget stale = stack.swapChain.renderTarget(0);
	REQUIRE(stale.valid());
	REQUIRE(stack.swapChain.recreate());
	REQUIRE_FALSE(stale.valid());

	acm::CommandPool pool = stack.device.createCommandPool();
	acm::CommandBuffer cmd = pool.allocate();
	REQUIRE_FALSE(cmd.begin());
	REQUIRE(cmd.beginRendering(stale));
	REQUIRE(cmd.error());
	REQUIRE_FALSE(cmd.end());

	// A fresh target from the recreated swapchain records cleanly after begin().
	REQUIRE_FALSE(cmd.begin());
	REQUIRE_FALSE(cmd.beginRendering(stack.swapChain.renderTarget(0)));
	cmd.endRendering();
	REQUIRE_FALSE(cmd.error());
	REQUIRE_FALSE(cmd.end());
}

// Retention: a command buffer keeps what it recorded alive until it is begun again. Every
// handle is dropped after it is recorded, and a sweep runs before the submission, which
// would have destroyed them all: the picture is right only if they were still there.
TEST_CASE("a command buffer keeps dropped resources alive until it is submitted", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	acm::Buffer readback = device.createBuffer(size_t(kSize) * kSize * 4, acm::BufferUsage::TransferDst);
	REQUIRE(readback.valid());
	REQUIRE_FALSE(device.submitSync([&](acm::CommandBuffer& cmd)
									{
										{
											Scene s = buildScene(device);
											cmd.bindComputePipeline(s.compute);
											cmd.bindComputeDescriptorSet(s.compute, s.computeSet);
											cmd.dispatch(4);
											cmd.beginRendering(s.target);
											cmd.setViewportAndScissor({kSize, kSize});
											cmd.bindPipeline(s.layoutPipeline);
											cmd.bindDescriptorSet(s.layoutPipeline, s.set);
											cmd.draw(3);
											cmd.endRendering();
											cmd.copyTextureToBuffer(s.color, readback);
										}
										device.waitIdle(); }));

	const auto* px = static_cast<const uint8_t*>(readback.map());
	REQUIRE(px != nullptr);
	const size_t center = (size_t(kSize / 2) * kSize + kSize / 2) * 4;
	CHECK(px[center + 0] < 60);
	CHECK(px[center + 1] < 60);
	CHECK(px[center + 2] > 200);
	readback.unmap();
}

// The allocator gives a buffer larger than its blocks a block of its own, which the next such
// buffer reuses once the first is gone, so the block count says whether the first still lives.
TEST_CASE("begin lets go of what the last recording retained", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());
	acm::CommandPool pool = device.createCommandPool();
	acm::CommandBuffer cmd = pool.allocate();
	REQUIRE(cmd.valid());

	constexpr size_t large = size_t(65) << 20;
	REQUIRE_FALSE(cmd.begin());
	cmd.bufferBarrier(device.createBuffer(large, acm::BufferUsage::Storage), acm::ShaderStage::Compute, acm::ShaderStage::Compute);
	REQUIRE_FALSE(cmd.error());
	REQUIRE_FALSE(cmd.end());
	REQUIRE(device.memoryBlockCount() == 1);

	const auto blocksWithAnother = [&]
	{
		device.waitIdle();
		REQUIRE(device.createBuffer(large, acm::BufferUsage::Storage).valid());
		return device.memoryBlockCount();
	};
	SECTION("submitting it does not, since it may be submitted again")
	{
		REQUIRE_FALSE(device.submitSync(cmd));
		CHECK(blocksWithAnother() == 2);
	}
	SECTION("beginning it again does")
	{
		REQUIRE_FALSE(cmd.begin());
		REQUIRE_FALSE(cmd.end());
		CHECK(blocksWithAnother() == 1);
	}
	SECTION("dropping it does")
	{
		cmd.reset();
		CHECK(blocksWithAnother() == 1);
	}
}
