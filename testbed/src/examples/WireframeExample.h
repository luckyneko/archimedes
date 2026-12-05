/*
 *  Created by LuckyNeko on 19/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#pragma once

#include "Example.h"

#include <vector>

// Polygon mode + wide lines: a spinning cube drawn as wireframe (PolygonMode::Line,
// lineWidth > 1). Both are feature-gated — the pipeline falls back to fill / width 1 and
// warns when fillModeNonSolid / wideLines are unavailable, exercising the
// degrade-with-a-warning path. Single window, depth + 4x MSAA (so the lines resolve
// cleanly).
class WireframeExample : public Example
{
public:
	ExampleConfig config() override;
	bool onInit(acm::Device& device, const std::vector<RenderContext*>& views) override;
	acm::Error onUpdate(acm::Device& device, float time) override;
	acm::Error onRenderView(uint32_t viewIndex, float time) override;
	void onShutdown() override;

private:
	std::vector<RenderContext*> m_views;

	acm::Buffer m_vertexBuffer;
	acm::Buffer m_indexBuffer;
	uint32_t m_indexCount{0};
	acm::Buffer m_uniform; // { mvp, model, color }
	acm::DescriptorSetLayout m_layout;
	acm::DescriptorSet m_descriptor;
	acm::Pipeline m_pipeline;
};
