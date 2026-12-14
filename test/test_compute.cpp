/*
 *  Created by LuckyNeko on 19/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#include "test_spirv.h"
#include "vk_test_helpers.h"

#include <archimedes/archimedes.h>

#include <catch2/catch_all.hpp>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// Integration: a compute pipeline dispatched over a storage buffer, read back on the
// CPU. The storage-buffer descriptor (the writable resource compute needs) is the same
// one the graphics tests use. Surface-free — needs only a graphics/compute queue.

TEST_CASE("a compute shader fills a storage buffer", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	// 256 elements = 4 workgroups of local_size_x = 64 (so no bounds check needed).
	constexpr uint32_t kCount = 256;
	acm::Buffer storage = device.createBuffer(kCount * sizeof(uint32_t), acm::BufferUsage::Storage);
	REQUIRE(storage.valid());
	std::vector<uint32_t> zeros(kCount, 0);
	REQUIRE_FALSE(storage.write(zeros.data(), zeros.size() * sizeof(uint32_t)));

	acm::DescriptorSetLayout layout = device.createDescriptorSetLayout({
		{0, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute},
	});
	REQUIRE(layout.valid());
	acm::DescriptorSet descriptors = device.createDescriptorSet(layout);
	REQUIRE(descriptors.valid());
	REQUIRE_FALSE(descriptors.setBuffer(0, storage));

	acm::Shader compute = device.createShader(acmtest::computeFillSpirv());
	REQUIRE(compute.valid());
	acm::ComputePipeline pipeline = device.createComputePipeline(compute, layout);
	REQUIRE(pipeline.valid());
	acm::ComputePipeline retained = pipeline;
	pipeline.reset();
	REQUIRE_FALSE(pipeline.valid());
	REQUIRE(retained.valid());
	pipeline = std::move(retained);
	REQUIRE(pipeline.valid());
	REQUIRE_FALSE(retained.valid());

	// Dispatch 4 groups; submitSync records + submits + waits the queue idle.
	REQUIRE_FALSE(device.submitSync([&](acm::CommandBuffer& cmd)
									{
						  cmd.bindComputePipeline(pipeline);
						  cmd.bindComputeDescriptorSet(pipeline, descriptors);
						  cmd.dispatch(kCount / 64, 1, 1); }));

	// The shader wrote values[i] = i*2 + 1; the CPU reads them back.
	const auto* values = static_cast<const uint32_t*>(storage.map());
	REQUIRE(values != nullptr);
	bool allCorrect = true;
	for (uint32_t i = 0; i < kCount; ++i)
		if (values[i] != i * 2u + 1u)
			allCorrect = false;
	storage.unmap();
	REQUIRE(allCorrect);
}

// Each dispatch reads the push constants recorded before it: two dispatches of one pipeline,
// a push before each, write two runs, each from its own push.
TEST_CASE("push constants reach each dispatch recorded after them", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	constexpr uint32_t kRun = 64;
	acm::Buffer storage = device.createBuffer(2 * kRun * sizeof(uint32_t), acm::BufferUsage::Storage);
	REQUIRE(storage.valid());
	std::vector<uint32_t> zeros(2 * kRun, 0);
	REQUIRE_FALSE(storage.write(zeros.data(), zeros.size() * sizeof(uint32_t)));
	acm::DescriptorSetLayout layout = device.createDescriptorSetLayout({
		{0, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute},
	});
	acm::DescriptorSet descriptors = device.createDescriptorSet(layout);
	REQUIRE(descriptors.valid());
	REQUIRE_FALSE(descriptors.setBuffer(0, storage));

	acm::Shader shader = device.createShader(acmtest::pushFillSpirv());
	acm::ComputePipelineConfig config;
	config.pushConstantBytes = 2 * sizeof(uint32_t);
	acm::ComputePipeline pipeline = device.createComputePipeline(shader, layout, config);
	REQUIRE(pipeline.valid());

	// What a device cannot hold, or a part of a word, is refused when the pipeline is made.
	acm::ComputePipelineConfig tooMany;
	tooMany.pushConstantBytes = device.deviceInfo().limits.maxPushConstantsSize + 4;
	acm::ComputePipeline refused = device.createComputePipeline(shader, layout, tooMany);
	REQUIRE_FALSE(refused.valid());
	CHECK_THAT(refused.error().message(), Catch::Matchers::ContainsSubstring("maxPushConstantsSize"));
	acm::ComputePipelineConfig partWord;
	partWord.pushConstantBytes = 6;
	REQUIRE_FALSE(device.createComputePipeline(shader, layout, partWord).valid());

	const uint32_t first[2] = {0, 1000};
	const uint32_t second[2] = {kRun, 5000};
	REQUIRE_FALSE(device.submitSync([&](acm::CommandBuffer& cmd)
									{
										cmd.bindComputePipeline(pipeline);
										cmd.bindComputeDescriptorSet(pipeline, descriptors);
										cmd.pushConstants(pipeline, first, sizeof(first));
										cmd.dispatch(1);
										cmd.pushConstants(pipeline, second, sizeof(second));
										cmd.dispatch(1); }));

	const auto* values = static_cast<const uint32_t*>(storage.map());
	REQUIRE(values != nullptr);
	size_t wrong = 0;
	for (uint32_t i = 0; i < kRun; ++i)
	{
		wrong += values[i] != 1000 + i;
		wrong += values[kRun + i] != 5000 + i;
	}
	storage.unmap();
	CHECK(wrong == 0);
}

// The push constants are one block a command buffer, whichever pipeline they are pushed
// through: a compute push over the first two words of what a graphics pipeline reads
// recolours the draw that follows, on every device alike.
TEST_CASE("push constants are one block shared by graphics and compute pipelines", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	constexpr uint32_t kSize = 32;
	const acm::Extent2D extent{kSize, kSize};
	acm::Texture color = device.createTexture(acm::Format::B8G8R8A8_Unorm, extent);
	acm::RenderTarget target = device.createRenderTarget(color, acm::RenderTargetConfig{acm::RenderTargetFinish::CopySrc});
	REQUIRE(target.valid());
	acm::PipelineConfig drawConfig;
	drawConfig.pushConstantBytes = 5 * sizeof(float); // a vec4 colour, then the quad's left edge
	acm::Pipeline graphics = device.createPipeline(acm::PipelineShaders{device.createShader(acmtest::pushQuadVertSpirv()), device.createShader(acmtest::pushColourFragSpirv())}, target, drawConfig);
	REQUIRE(graphics.valid());

	constexpr uint32_t kRun = 64;
	acm::Buffer storage = device.createBuffer(kRun * sizeof(uint32_t), acm::BufferUsage::Storage);
	REQUIRE(storage.valid());
	acm::DescriptorSetLayout layout = device.createDescriptorSetLayout({
		{0, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute},
	});
	acm::DescriptorSet descriptors = device.createDescriptorSet(layout);
	REQUIRE(descriptors.valid());
	REQUIRE_FALSE(descriptors.setBuffer(0, storage));
	acm::ComputePipelineConfig fillConfig;
	fillConfig.pushConstantBytes = 2 * sizeof(uint32_t);
	acm::ComputePipeline compute = device.createComputePipeline(device.createShader(acmtest::pushFillSpirv()), layout, fillConfig);
	REQUIRE(compute.valid());

	// Red over the left half, pushed through the graphics pipeline. The fill's {first, base},
	// pushed through the compute pipeline, then lands on the colour's red and green: as floats
	// 0 is 0.0 and 0x3f800000 is 1.0, so the draw is green.
	acm::Buffer readback = device.createBuffer(size_t(kSize) * kSize * 4, acm::BufferUsage::TransferDst);
	REQUIRE(readback.valid());
	const float red[5] = {1.0f, 0.0f, 0.0f, 1.0f, -1.0f};
	const uint32_t fill[2] = {0, 0x3f800000};
	REQUIRE_FALSE(device.submitSync([&](acm::CommandBuffer& cmd)
									{
										cmd.pushConstants(graphics, red, sizeof(red));
										cmd.bindComputePipeline(compute);
										cmd.bindComputeDescriptorSet(compute, descriptors);
										cmd.pushConstants(compute, fill, sizeof(fill));
										cmd.dispatch(1);
										cmd.beginRendering(target);
										cmd.setViewportAndScissor(extent);
										cmd.bindPipeline(graphics);
										cmd.draw(6);
										cmd.endRendering();
										cmd.copyTextureToBuffer(color, readback); }));

	const auto* values = static_cast<const uint32_t*>(storage.map());
	REQUIRE(values != nullptr);
	size_t wrong = 0;
	for (uint32_t i = 0; i < kRun; ++i)
		wrong += values[i] != fill[1] + i;
	storage.unmap();
	CHECK(wrong == 0);

	const auto* px = static_cast<const uint8_t*>(readback.map());
	REQUIRE(px != nullptr);
	const uint8_t* left = px + (size_t(kSize / 2) * kSize + kSize / 4) * 4; // B, G, R, A
	const bool leftGreen = left[1] > 200 && left[2] < 60 && left[0] < 60;
	readback.unmap();
	CHECK(leftGreen);
}

TEST_CASE("a barrier feeds compute output into a graphics read in one command buffer", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	constexpr uint32_t kSize = 32;
	const acm::Extent2D extent{kSize, kSize};

	// One storage buffer (a vec4 color), seeded red so we can tell the compute ran.
	acm::Buffer storage = device.createBuffer(sizeof(float) * 4, acm::BufferUsage::Storage);
	REQUIRE(storage.valid());
	const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
	REQUIRE_FALSE(storage.write(red, sizeof(red)));

	// Binding 0 is visible to both the compute writer and the fragment reader.
	acm::DescriptorSetLayout layout = device.createDescriptorSetLayout({
		{0, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute | acm::ShaderStage::Fragment},
	});
	REQUIRE(layout.valid());
	acm::DescriptorSet descriptors = device.createDescriptorSet(layout);
	REQUIRE_FALSE(descriptors.setBuffer(0, storage));

	acm::ComputePipeline compute = device.createComputePipeline(device.createShader(acmtest::computeColorSpirv()), layout);
	REQUIRE(compute.valid());

	acm::Texture color = device.createTexture(acm::Format::B8G8R8A8_Unorm, extent);
	acm::RenderTarget target = device.createRenderTarget(color, acm::RenderTargetConfig{acm::RenderTargetFinish::CopySrc});
	acm::PipelineShaders shaders;
	shaders.vertex = device.createShader(acmtest::fullscreenVertSpirv());
	shaders.fragment = device.createShader(acmtest::storageReadFragSpirv());
	acm::PipelineConfig config;
	config.descriptorLayout = layout;
	acm::Pipeline graphics = device.createPipeline(shaders, target, config);
	REQUIRE(graphics.valid());

	acm::Buffer readback = device.createBuffer(size_t(kSize) * kSize * 4, acm::BufferUsage::TransferDst);

	// One command buffer: compute writes the color, a barrier makes it visible to the
	// fragment stage, then the draw reads it — all without a queue round-trip between.
	acm::CommandPool pool = device.createCommandPool();
	acm::CommandBuffer cmd = pool.allocate();
	REQUIRE_FALSE(cmd.begin());
	cmd.bindComputePipeline(compute);
	cmd.bindComputeDescriptorSet(compute, descriptors);
	cmd.dispatch(1);
	cmd.bufferBarrier(storage, acm::ShaderStage::Compute, acm::ShaderStage::Fragment);
	cmd.beginRendering(target);
	cmd.setViewportAndScissor(extent);
	cmd.bindPipeline(graphics);
	cmd.bindDescriptorSet(graphics, descriptors);
	cmd.draw(3);
	cmd.endRendering();
	cmd.copyTextureToBuffer(color, readback);
	REQUIRE_FALSE(cmd.end());

	REQUIRE_FALSE(device.submitSync(cmd));

	// The center pixel is the compute-written green, not the seeded red — proving the
	// fragment read saw the compute write through the barrier.
	const auto* px = static_cast<const uint8_t*>(readback.map());
	const size_t center = (size_t(kSize / 2) * kSize + kSize / 2) * 4;
	const uint8_t b = px[center + 0], g = px[center + 1], r = px[center + 2];
	readback.unmap();
	REQUIRE(g > 200);
	REQUIRE(r < 60);
	REQUIRE(b < 60);
}

// A compute read ordered against what wrote its image, round after round in one command
// buffer: each round writes the image in its own color and copies every texel into its own
// buffer. A texel of an earlier round's color is a read that ran ahead of its round's write;
// one of a later round's color is a write that ran ahead of the previous round's read.

// Round `round`'s color, unlike any other round's.
static void roundColor(uint32_t round, float (&color)[4])
{
	color[0] = float(round + 1) / 255.0f;
	color[1] = float(255 - round) / 255.0f;
	color[2] = 0.0f;
	color[3] = 1.0f;
}

// A color as packUnorm4x8 packs it: red in the low byte.
static uint32_t packedColor(const float (&color)[4])
{
	uint32_t packed = 0;
	for (int c = 3; c >= 0; --c)
		packed = (packed << 8) | uint32_t(color[c] * 255.0f + 0.5f);
	return packed;
}

// Checks that every texel a round read back is the round's color, and names the first that is not.
static void checkRound(acm::Buffer& texels, size_t texelCount, uint32_t round)
{
	float color[4];
	roundColor(round, color);
	const uint32_t expected = packedColor(color);
	const auto* words = static_cast<const uint32_t*>(texels.map());
	REQUIRE(words != nullptr);
	size_t wrong = 0;
	size_t first = 0;
	for (size_t t = 0; t < texelCount; ++t)
	{
		if (words[t] != expected && wrong++ == 0)
			first = t;
	}
	const uint32_t firstValue = words[first];
	texels.unmap();
	INFO("round " << round << ": " << wrong << " of " << texelCount << " texels wrong; texel " << first << " is 0x" << std::hex << firstValue << ", not 0x" << expected);
	CHECK(wrong == 0);
}

// Integration: a render target drawn, read by a compute shader, and drawn again, in one
// command buffer submitted once. A Sampled finish read by Compute barriers the drawing
// straight into the compute stage, and the target's next pass waits for that read before it
// clears. Each round draws many full-screen instances, so the drawing lasts long enough for a
// missing dependency to show. Recorded instead with a CopySrc finish, a transition to General
// and imageLoad, both failures showed on MoltenVK 1.4.1: the next pass waited only for a copy
// (archimedes' gap, since fixed), and the read was ordered after the drawing only through the
// idle transfer stage, a chain MoltenVK does not honour. SwiftShader drains its work at every
// barrier, so it shows neither.
TEST_CASE("a target finished for compute is read and drawn again in one command buffer", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	constexpr uint32_t kSize = 1024;
	constexpr uint32_t kInstances = 32;
	const acm::Extent2D extent{kSize, kSize};
	const size_t texelCount = size_t(kSize) * kSize;

	acm::Texture texture = device.createTexture(acm::Format::R8G8B8A8_Unorm, extent);
	REQUIRE(texture.valid());
	acm::RenderTargetConfig targetConfig;
	targetConfig.sampledBy = acm::ShaderStage::Compute;
	acm::RenderTarget target = device.createRenderTarget(texture, targetConfig);
	REQUIRE(target.valid());

	// A Sampled finish read by no stage has no barrier to make.
	targetConfig.sampledBy = acm::ShaderStage(0);
	const acm::RenderTarget unread = device.createRenderTarget(texture, targetConfig);
	REQUIRE_FALSE(unread.valid());
	CHECK_THAT(unread.error().message(), Catch::Matchers::ContainsSubstring("sampledBy"));

	acm::DescriptorSetLayout drawLayout = device.createDescriptorSetLayout({
		{0, acm::DescriptorType::UniformBuffer, acm::ShaderStage::Fragment},
	});
	acm::DescriptorSetLayout readLayout = device.createDescriptorSetLayout({
		{0, acm::DescriptorType::SampledImage, acm::ShaderStage::Compute},
		{1, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute},
	});
	REQUIRE(drawLayout.valid());
	REQUIRE(readLayout.valid());
	acm::PipelineConfig drawConfig;
	drawConfig.descriptorLayout = drawLayout;
	acm::Pipeline drawPipeline = device.createPipeline(acm::PipelineShaders{device.createShader(acmtest::fullscreenVertSpirv()),
																			device.createShader(acmtest::colorUniformFragSpirv())},
													   target, drawConfig);
	acm::ComputePipeline readPipeline = device.createComputePipeline(device.createShader(acmtest::computeSampledImageToBufferSpirv()), readLayout);
	REQUIRE(drawPipeline.valid());
	REQUIRE(readPipeline.valid());

	const auto run = [&](uint32_t rounds)
	{
		std::vector<acm::Buffer> colors, texels;
		std::vector<acm::DescriptorSet> drawSets, readSets;
		for (uint32_t round = 0; round < rounds; ++round)
		{
			float color[4];
			roundColor(round, color);
			colors.push_back(device.createBuffer(sizeof(color), acm::BufferUsage::Uniform));
			texels.push_back(device.createBuffer(texelCount * 4, acm::BufferUsage::Storage));
			drawSets.push_back(device.createDescriptorSet(drawLayout));
			readSets.push_back(device.createDescriptorSet(readLayout));
			REQUIRE_FALSE(colors.back().write(color, sizeof(color)));
			REQUIRE_FALSE(drawSets.back().setBuffer(0, colors.back()));
			REQUIRE_FALSE(readSets.back().setSampledImage(0, texture));
			REQUIRE_FALSE(readSets.back().setBuffer(1, texels.back()));
		}

		acm::CommandPool pool = device.createCommandPool();
		acm::CommandBuffer cmd = pool.allocate();
		REQUIRE(cmd.valid());
		REQUIRE_FALSE(cmd.begin());
		for (uint32_t round = 0; round < rounds; ++round)
		{
			cmd.beginRendering(target);
			cmd.setViewportAndScissor(extent);
			cmd.bindPipeline(drawPipeline);
			cmd.bindDescriptorSet(drawPipeline, drawSets[round]);
			cmd.draw(3, kInstances);
			cmd.endRendering();
			cmd.bindComputePipeline(readPipeline);
			cmd.bindComputeDescriptorSet(readPipeline, readSets[round]);
			cmd.dispatch(kSize / 8, kSize / 8);
		}
		REQUIRE_FALSE(cmd.error());
		REQUIRE_FALSE(cmd.end());
		REQUIRE_FALSE(device.submitSync(cmd));

		for (uint32_t round = 0; round < rounds; ++round)
			checkRound(texels[round], texelCount, round);
	};

	// One pass is the drawing against its read; pass after pass adds each read against the
	// next pass's clear.
	SECTION("one pass")
	{
		run(1);
	}
	SECTION("pass after pass")
	{
		run(8);
	}
}

// Integration: transitionImage told the stages, around an image a compute shader writes as
// a storage image and another samples. Each round transitions it to General for the write,
// after the previous round's read, then to ShaderReadOnly for the read. Without the stages,
// ShaderReadOnly would be a fragment shader's, and neither barrier would reach the read.
TEST_CASE("transitionImage orders compute writes against compute samples of one image", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);
	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);
	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	constexpr uint32_t kSize = 1024;
	constexpr uint32_t kRounds = 8;
	const size_t texelCount = size_t(kSize) * kSize;

	// R8G8B8A8_Unorm is a mandated storage-image format; a color texture is always sampled.
	acm::Texture image = device.createTexture(acm::Format::R8G8B8A8_Unorm, acm::Extent2D{kSize, kSize}, acm::TextureConfig{false, true});
	REQUIRE(image.valid());

	acm::DescriptorSetLayout writeLayout = device.createDescriptorSetLayout({
		{0, acm::DescriptorType::StorageImage, acm::ShaderStage::Compute},
		{1, acm::DescriptorType::UniformBuffer, acm::ShaderStage::Compute},
	});
	acm::DescriptorSetLayout readLayout = device.createDescriptorSetLayout({
		{0, acm::DescriptorType::SampledImage, acm::ShaderStage::Compute},
		{1, acm::DescriptorType::StorageBuffer, acm::ShaderStage::Compute},
	});
	REQUIRE(writeLayout.valid());
	REQUIRE(readLayout.valid());
	acm::ComputePipeline writePipeline = device.createComputePipeline(device.createShader(acmtest::computeStoreColorImageSpirv()), writeLayout);
	acm::ComputePipeline readPipeline = device.createComputePipeline(device.createShader(acmtest::computeSampledImageToBufferSpirv()), readLayout);
	REQUIRE(writePipeline.valid());
	REQUIRE(readPipeline.valid());

	std::vector<acm::Buffer> colors, texels;
	std::vector<acm::DescriptorSet> writeSets, readSets;
	for (uint32_t round = 0; round < kRounds; ++round)
	{
		float color[4];
		roundColor(round, color);
		colors.push_back(device.createBuffer(sizeof(color), acm::BufferUsage::Uniform));
		texels.push_back(device.createBuffer(texelCount * 4, acm::BufferUsage::Storage));
		writeSets.push_back(device.createDescriptorSet(writeLayout));
		readSets.push_back(device.createDescriptorSet(readLayout));
		REQUIRE_FALSE(colors.back().write(color, sizeof(color)));
		REQUIRE_FALSE(writeSets.back().setStorageImage(0, image));
		REQUIRE_FALSE(writeSets.back().setBuffer(1, colors.back()));
		REQUIRE_FALSE(readSets.back().setSampledImage(0, image));
		REQUIRE_FALSE(readSets.back().setBuffer(1, texels.back()));
	}

	acm::CommandPool pool = device.createCommandPool();
	acm::CommandBuffer cmd = pool.allocate();
	REQUIRE(cmd.valid());
	REQUIRE_FALSE(cmd.begin());
	for (uint32_t round = 0; round < kRounds; ++round)
	{
		const acm::ImageLayout previous = round == 0 ? acm::ImageLayout::Undefined : acm::ImageLayout::ShaderReadOnly;
		cmd.transitionImage(image, previous, acm::ImageLayout::General, acm::ShaderStage::Compute);
		cmd.bindComputePipeline(writePipeline);
		cmd.bindComputeDescriptorSet(writePipeline, writeSets[round]);
		cmd.dispatch(kSize / 8, kSize / 8);
		cmd.transitionImage(image, acm::ImageLayout::General, acm::ImageLayout::ShaderReadOnly, acm::ShaderStage::Compute);
		cmd.bindComputePipeline(readPipeline);
		cmd.bindComputeDescriptorSet(readPipeline, readSets[round]);
		cmd.dispatch(kSize / 8, kSize / 8);
	}
	REQUIRE_FALSE(cmd.error());
	REQUIRE_FALSE(cmd.end());
	REQUIRE_FALSE(device.submitSync(cmd));

	for (uint32_t round = 0; round < kRounds; ++round)
		checkRound(texels[round], texelCount, round);
}
