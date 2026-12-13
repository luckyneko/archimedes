/*
 *  Created by LuckyNeko on 07/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#pragma once

#include "archimedes/acmTypes.h"
#include "archimedes/acmVersion.h"

#include <array>
#include <string>
#include <vector>

namespace acm
{
	struct QueueInfo
	{
		uint32_t family{0};
		uint32_t count{0};
		bool graphics{false};
		bool compute{false};
		bool transfer{false};
	};

	// The curated subset of optional device features the renderer can make use of.
	// On a DeviceInfo it reports availability; on a Device (enabledFeatures()) it reports what
	// was actually turned on (the available subset). Extend as new features are wired.
	struct DeviceFeatures
	{
		static DeviceFeatures AllKnown() { return {true, true, true, true, true}; }

		bool fillModeNonSolid{false};  // POLYGON_MODE_LINE / POINT — wireframe
		bool wideLines{false};		   // lineWidth > 1.0
		bool samplerAnisotropy{false}; // anisotropic texture filtering
		bool sampleRateShading{false}; // per-sample shading (MSAA inside primitives)
		// A fragment shader writing a storage buffer or storage image. Without it, every
		// storage buffer and image a fragment shader declares must be read-only (`readonly`
		// in GLSL); compute-stage writes need no feature.
		bool fragmentStoresAndAtomics{false};
	};

	// The device limits a caller sizes its work to, from the physical device's properties: the
	// curated subset some caller needs, among them every limit archimedes refuses a call for
	// exceeding, so a caller can keep inside a limit rather than learn it from a refusal. Each is
	// at least the minimum Vulkan 1.3 guarantees. Reported, not negotiated: DeviceConfig cannot
	// require one. Extend as a caller needs another.
	struct DeviceLimits
	{
		uint32_t maxImageDimension2D{0}; // texels on a side of a 2D texture
		// The extent rendering may cover, and a viewport's: with the texture's side, what bounds a
		// render target drawn whole.
		uint32_t maxFramebufferWidth{0};
		uint32_t maxFramebufferHeight{0};
		std::array<uint32_t, 2> maxViewportDimensions{0, 0};
		uint32_t maxUniformBufferRange{0}; // bytes one uniform buffer descriptor spans
		uint32_t maxStorageBufferRange{0}; // bytes one storage buffer descriptor spans
		// workgroups one dispatch launches, along x, y and z
		std::array<uint32_t, 3> maxComputeWorkGroupCount{0, 0, 0};
		uint32_t maxPushConstantsSize{0}; // bytes of push constants a pipeline may declare
	};

	struct DeviceConfig
	{
		// Required features must be available or device creation fails with an Error.
		acm::DeviceFeatures requiredFeatures;
		// Optional features are enabled when available. The default preserves the
		// original behavior: enable every curated feature the selected device supports.
		acm::DeviceFeatures optionalFeatures{acm::DeviceFeatures::AllKnown()};
	};

	struct DeviceInfo
	{
		uint32_t index{0};
		std::string name;
		acm::Version apiVersion;
		acm::PhysicalDeviceType type{acm::PhysicalDeviceType::Other};
		std::vector<acm::QueueInfo> queues;
		acm::DeviceFeatures features; // what this physical device supports (of the curated set)
		acm::DeviceLimits limits;	  // what this physical device allows (of the curated set)
	};

	struct DeviceOption
	{
		uint32_t deviceIndex{0};
		uint32_t queueFamily{0};
	};

	struct DevicePreferences
	{
		// Physical-device kinds, most preferred first. Kinds not listed sort after the listed
		// ones; empty means "no ranking" and keeps enumeration order. graphicsOptions() and
		// surfaceOptions(...) use Default() explicitly. The sort is stable, so devices of the
		// same kind keep enumeration order.
		std::vector<acm::PhysicalDeviceType> types;

		// Hardware devices first and the CPU device last: a caller that takes the first
		// option gets a GPU when one exists and the CPU device otherwise.
		static DevicePreferences Default()
		{
			DevicePreferences preferences;
			preferences.types = {
				acm::PhysicalDeviceType::DiscreteGpu,
				acm::PhysicalDeviceType::IntegratedGpu,
				acm::PhysicalDeviceType::VirtualGpu,
				acm::PhysicalDeviceType::Other,
				acm::PhysicalDeviceType::Cpu,
			};
			return preferences;
		}

		// The CPU device first, for callers that choose the CPU pathway on purpose. Hardware
		// devices follow, so check DeviceInfo::type when the CPU device is required.
		static DevicePreferences Cpu()
		{
			DevicePreferences preferences = Default();
			preferences.types = {
				acm::PhysicalDeviceType::Cpu,
				acm::PhysicalDeviceType::DiscreteGpu,
				acm::PhysicalDeviceType::IntegratedGpu,
				acm::PhysicalDeviceType::VirtualGpu,
				acm::PhysicalDeviceType::Other,
			};
			return preferences;
		}
	};

	struct SurfacePreferences
	{
		// Empty means "no ranking preference"; surfaceOptions(surface) uses Default()
		// explicitly. Provide only the axes you want to rank.
		std::vector<acm::SurfaceFormat> formats;
		std::vector<acm::PresentMode> presentModes;

		// Safe general-purpose choice for mixed GUI and shader-rendered content.
		static SurfacePreferences Default()
		{
			// Non-encoding (UNORM) surface formats first: the driver stores what a shader
			// writes without applying the linear->sRGB transfer function, so producers own
			// their encoding. FIFO is the portable vsynced present mode.
			SurfacePreferences preferences;
			preferences.formats = {
				{acm::Format::B8G8R8A8_Unorm, acm::ColorSpace::SrgbNonlinear},
				{acm::Format::R8G8B8A8_Unorm, acm::ColorSpace::SrgbNonlinear},
			};
			preferences.presentModes = {
				acm::PresentMode::Fifo,
				acm::PresentMode::Mailbox,
				acm::PresentMode::FifoRelaxed,
				acm::PresentMode::Immediate,
			};
			return preferences;
		}

		// Prefer hardware sRGB attachment encoding for linear-color renderers.
		static SurfacePreferences HardwareSrgb()
		{
			SurfacePreferences preferences = Default();
			preferences.formats = {
				{acm::Format::B8G8R8A8_Srgb, acm::ColorSpace::SrgbNonlinear},
				{acm::Format::R8G8B8A8_Srgb, acm::ColorSpace::SrgbNonlinear},
			};
			return preferences;
		}

		// Prefer lower input latency over guaranteed vsync pacing.
		static SurfacePreferences LowLatency()
		{
			SurfacePreferences preferences = Default();
			preferences.presentModes = {
				acm::PresentMode::Mailbox,
				acm::PresentMode::Immediate,
				acm::PresentMode::FifoRelaxed,
				acm::PresentMode::Fifo,
			};
			return preferences;
		}
	};

	struct SurfaceOption
	{
		acm::DeviceOption device;
		acm::SurfaceFormat format;
		acm::PresentMode presentMode{acm::PresentMode::Fifo};
		acm::SurfaceCapabilities capabilities;
	};

	struct SurfaceDeviceSupport
	{
		uint32_t deviceIndex{0};
		std::vector<bool> queuePresentSupport;
		std::vector<acm::SurfaceFormat> formats;
		std::vector<acm::PresentMode> presentModes;
		acm::SurfaceCapabilities capabilities;
	};
} // namespace acm
