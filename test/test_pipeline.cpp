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

// Integration: builds an acm::Shader + acm::Pipeline against a headless
// swapchain target, using the precompiled SPIR-V in test_spirv.h. SKIPs
// without a live driver / headless surface / swapchain support.

TEST_CASE("Shader rejects empty SPIR-V, accepts valid", "[acm][gpu]")
{
	acmtest::HeadlessStack s;
	if (!acmtest::buildHeadlessStack(s))
		return;

	REQUIRE_FALSE(s.device.createShader(std::vector<char>{}).valid());

	acm::Shader vert = s.device.createShader(acmtest::triangleVertSpirv());
	REQUIRE(vert.valid());
	acm::Shader retained = vert;
	vert.reset();
	REQUIRE_FALSE(vert.valid());
	REQUIRE(retained.valid());
}

TEST_CASE("Pipeline builds from shaders + render target", "[acm][gpu]")
{
	acmtest::HeadlessStack s;
	if (!acmtest::buildHeadlessStack(s))
		return;

	acm::Shader vert = s.device.createShader(acmtest::triangleVertSpirv());
	acm::Shader frag = s.device.createShader(acmtest::triangleFragSpirv());
	REQUIRE(vert.valid());
	REQUIRE(frag.valid());

	const acm::PipelineShaders shaders{vert, frag};
	acm::Pipeline pipeline = s.device.createPipeline(shaders, s.swapChain.renderTarget(0));
	REQUIRE(pipeline.valid());

	acm::PipelineConfig incompatible;
	incompatible.depth = acm::DepthState::TestWrite();
	REQUIRE_FALSE(s.device.createPipeline(shaders, s.swapChain.renderTarget(0), incompatible).valid());

	acm::Texture texture = s.device.createTexture(acm::Format::B8G8R8A8_Unorm, acm::Extent2D{32, 32});
	acm::RenderTarget depthTarget = s.device.createRenderTarget(texture, acm::RenderTargetConfig{acm::RenderTargetFinish::CopySrc, true});
	REQUIRE(depthTarget.valid());
	acm::PipelineConfig writeOnlyDepth;
	writeOnlyDepth.depth.write = true;
	REQUIRE_FALSE(s.device.createPipeline(shaders, depthTarget, writeOnlyDepth).valid());

	acm::Pipeline retained = pipeline;
	pipeline.reset();
	REQUIRE_FALSE(pipeline.valid());
	REQUIRE(retained.valid());
	pipeline = std::move(retained);
	REQUIRE(pipeline.valid());
	REQUIRE_FALSE(retained.valid());

	// The shaders are only needed at creation time; dropping them must not affect
	// the already-built pipeline.
	vert.reset();
	frag.reset();
	REQUIRE(pipeline.valid());
}

// Each draw reads the push constants recorded before it, in its vertex and its fragment
// shader: two draws of one pipeline, a push before each, fill the target's two halves, each
// in its own push's colour.
TEST_CASE("push constants reach the vertex and fragment shaders of each draw after them", "[acm][gpu]")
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
	const acm::PipelineShaders shaders{device.createShader(acmtest::pushQuadVertSpirv()), device.createShader(acmtest::pushColourFragSpirv())};
	acm::PipelineConfig config;
	config.pushConstantBytes = 5 * sizeof(float); // a vec4 colour, then the quad's left edge
	acm::Pipeline pipeline = device.createPipeline(shaders, target, config);
	REQUIRE(pipeline.valid());

	acm::PipelineConfig tooMany;
	tooMany.pushConstantBytes = device.deviceInfo().limits.maxPushConstantsSize + 4;
	acm::Pipeline refused = device.createPipeline(shaders, target, tooMany);
	REQUIRE_FALSE(refused.valid());
	CHECK_THAT(refused.error().message(), Catch::Matchers::ContainsSubstring("maxPushConstantsSize"));
	acm::PipelineConfig partWord;
	partWord.pushConstantBytes = 18;
	REQUIRE_FALSE(device.createPipeline(shaders, target, partWord).valid());

	acm::Buffer readback = device.createBuffer(size_t(kSize) * kSize * 4, acm::BufferUsage::TransferDst);
	REQUIRE(readback.valid());
	const float red[5] = {1.0f, 0.0f, 0.0f, 1.0f, -1.0f};
	const float green[5] = {0.0f, 1.0f, 0.0f, 1.0f, 0.0f};
	REQUIRE_FALSE(device.submitSync([&](acm::CommandBuffer& cmd)
									{
										cmd.beginRendering(target);
										cmd.setViewportAndScissor(extent);
										cmd.bindPipeline(pipeline);
										cmd.pushConstants(pipeline, red, sizeof(red));
										cmd.draw(6);
										cmd.pushConstants(pipeline, green, sizeof(green));
										cmd.draw(6);
										cmd.endRendering();
										cmd.copyTextureToBuffer(color, readback); }));

	const auto* px = static_cast<const uint8_t*>(readback.map());
	REQUIRE(px != nullptr);
	const size_t row = size_t(kSize / 2) * kSize;
	const uint8_t* left = px + (row + kSize / 4) * 4;	   // B, G, R, A
	const uint8_t* right = px + (row + 3 * kSize / 4) * 4; // B, G, R, A
	const bool leftRed = left[2] > 200 && left[1] < 60 && left[0] < 60;
	const bool rightGreen = right[1] > 200 && right[2] < 60 && right[0] < 60;
	readback.unmap();
	CHECK(leftRed);
	CHECK(rightGreen);
}

TEST_CASE("Pipeline is invalid when a shader is", "[acm][gpu]")
{
	acmtest::HeadlessStack s;
	if (!acmtest::buildHeadlessStack(s))
		return;

	acm::Shader frag = s.device.createShader(acmtest::triangleFragSpirv());
	REQUIRE(frag.valid());

	// A null vertex shader can't build a pipeline.
	acm::Pipeline pipeline = s.device.createPipeline(acm::PipelineShaders{acm::Shader(), frag}, s.swapChain.renderTarget(0));
	REQUIRE_FALSE(pipeline.valid());
}

TEST_CASE("Command buffer refuses a pipeline incompatible with the active render target", "[acm][gpu]")
{
	acm::Instance instance = acmtest::createInstance();
	acmtest::requireInstance(instance);

	uint32_t queueIndex = 0;
	const acm::DeviceInfo* gpu = acmtest::selectGraphicsDevice(instance, queueIndex);

	acm::Device device = instance.createDevice(*gpu, queueIndex);
	REQUIRE(device.valid());

	constexpr uint32_t kSize = 64;
	const acm::Extent2D extent{kSize, kSize};

	acm::Texture noDepthTexture = device.createTexture(acm::Format::B8G8R8A8_Unorm, extent);
	acm::RenderTarget noDepthTarget = device.createRenderTarget(noDepthTexture, acm::RenderTargetConfig{acm::RenderTargetFinish::CopySrc});
	REQUIRE(noDepthTarget.valid());

	acm::Shader vert = device.createShader(acmtest::triangleVertSpirv());
	acm::Shader frag = device.createShader(acmtest::triangleFragSpirv());
	REQUIRE(vert.valid());
	REQUIRE(frag.valid());

	acm::Pipeline noDepthPipeline = device.createPipeline(acm::PipelineShaders{vert, frag}, noDepthTarget);
	REQUIRE(noDepthPipeline.valid());

	acm::Texture depthTexture = device.createTexture(acm::Format::B8G8R8A8_Unorm, extent);
	acm::RenderTarget depthTarget = device.createRenderTarget(depthTexture, acm::RenderTargetConfig{acm::RenderTargetFinish::CopySrc, true});
	REQUIRE(depthTarget.valid());

	acm::Buffer readback = device.createBuffer(size_t(kSize) * kSize * 4, acm::BufferUsage::TransferDst);
	REQUIRE(readback.valid());

	acm::CommandPool pool = device.createCommandPool();
	acm::CommandBuffer cmd = pool.allocate();
	REQUIRE(cmd.valid());
	REQUIRE_FALSE(cmd.begin());
	cmd.beginRendering(depthTarget); // clears to black
	cmd.setViewportAndScissor(extent);
	REQUIRE(cmd.bindPipeline(noDepthPipeline));
	REQUIRE(cmd.draw(3));
	REQUIRE(cmd.error());
	cmd.endRendering();
	cmd.copyTextureToBuffer(depthTexture, readback);
	REQUIRE_FALSE(cmd.end());

	REQUIRE_FALSE(device.submitSync(cmd));

	const size_t center = (size_t(kSize / 2) * kSize + kSize / 2) * 4;
	const uint8_t* pixel = static_cast<const uint8_t*>(readback.map()) + center;
	REQUIRE(pixel[2] < 60);
	REQUIRE(pixel[1] < 60);
	REQUIRE(pixel[0] < 60);
	readback.unmap();
}
