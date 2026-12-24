# archimedes [![CI](https://github.com/luckyneko/archimedes/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/luckyneko/archimedes/actions/workflows/ci.yml)
C++17 Vulkan-based 2D/3D renderer

Archimedes is an early-stage renderer built as a static library. It currently targets a
small, explicit `acm::` API over Vulkan 1.3: swapchain rendering, offscreen
render-to-texture, texture upload/sampling, vertex/index/uniform/storage buffers,
descriptor sets, dynamic uniforms, push constants, depth, MSAA, mipmaps, compute pipelines, and a live
testbed. macOS runs through MoltenVK; the repo vendors the Vulkan runtime pieces needed
by runnable targets, so no system install is required for the normal build. A **CPU
device** (SwiftShader, a CPU implementation of Vulkan) can be staged beside every runnable
target, so the same rendering and compute code runs where no GPU driver works, or on the
CPU by choice.

The architecture is described in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md); build and
CI details are in [docs/TOOLING.md](docs/TOOLING.md), tests and benchmarks in
[docs/TESTING.md](docs/TESTING.md), and known limitations in
[docs/ROUGH-EDGES.md](docs/ROUGH-EDGES.md). Contributor rules are in [CLAUDE.md](CLAUDE.md)
and [AGENTS.md](AGENTS.md).

## Build / Integrate

Archimedes builds out-of-source only.

### To build stand-alone

```sh
git clone https://github.com/luckyneko/archimedes.git
cd archimedes
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

The first configure fetches pinned dependencies into `.cache/fetch/` and extracts them
under the build directory. GPU tests run once per device kind present (a hardware device
and the CPU device). With the CPU driver staged they run even on a machine with no GPU
driver; without it, a test whose device is unavailable SKIPs.

### To build only the library

```sh
cmake -S . -B build-lib \
  -DARCHIMEDES_BUILD_TESTBED=OFF \
  -DARCHIMEDES_BUILD_TESTING=OFF \
  -DARCHIMEDES_BUILD_BENCHMARK=OFF
cmake --build build-lib
```

### To add to your CMakeLists.txt

```cmake
add_subdirectory("path/to/archimedes")

add_executable(my-app main.cpp)
target_link_libraries(my-app PRIVATE archimedes)
```

`archimedes` itself links only `Vulkan::Headers`, because it is a static library. A
runnable executable that creates Vulkan objects must also link a Vulkan loader. The
repo exposes version-locked helper functions after `add_subdirectory`:

```cmake
add_subdirectory("path/to/archimedes")

acm_require_vulkan_runtime()

add_executable(my-app main.cpp)
target_link_libraries(my-app PRIVATE archimedes Vulkan::Loader)
acm_stage_vulkan_runtime(my-app)
```

`acm_stage_vulkan_runtime(my-app)` copies the staged drivers next to the binary — MoltenVK
on macOS, and the SwiftShader CPU driver wherever `ARCHIMEDES_SOFTWARE_VULKAN` (default ON)
found one — and, off Windows, emits a `run_my-app.sh` launcher. `acm::Instance` loads the
CPU driver directly from the binary's `vulkan/` folder (no environment variables, so it also
works in an elevated Windows process); call `acm::useStagedVulkanRuntime()` at startup so a
direct launch on macOS finds MoltenVK too. Pick a device
with `instance.graphicsOptions()` (hardware first, the CPU device last) or
`instance.graphicsOptions(acm::DevicePreferences::Cpu())`. To share the machine with your own
thread pool, cap the CPU driver's threads with
`acm::useStagedVulkanRuntime(acm::RuntimeConfig{threads})`.

A target that carries its own GLSL can have it compiled at build time and embedded, so no
`.spv` file is staged beside the binary:

```cmake
acm_embed_shaders(my-app NAMESPACE myapp SHADERS shaders/scene.vert shaders/scene.frag)
```

That gives `my-app` a generated header, `my-appshaders.h`, declaring
`const std::vector<char>& myapp::sceneVert()` and `sceneFrag()`, ready for
`device.createShader(...)`. The compiler is a system `glslc` or `glslangValidator`, else
glslang built from source on the first call ([docs/TOOLING.md](docs/TOOLING.md#glslang-and-shaders)).

SwiftShader and MoltenVK are Apache-2.0: their licence texts are staged beside them
(`vulkan/vk_swiftshader.LICENSE.txt`, `vulkan/vk_swiftshader.THIRD_PARTY_LICENSES.txt`,
`vulkan/MoltenVK.LICENSE`) — ship them with the binary. For your own notices,
`ACM_VULKAN_COMPONENTS` lists every third-party component archimedes supplied, with each one's
name, version, licence and licence files
([cmake/acmVulkanNotices.cmake](cmake/acmVulkanNotices.cmake),
[docs/TOOLING.md](docs/TOOLING.md#the-vulkan-runtime)).

The CPU driver comes from a pinned prebuilt where one is published for the host
(linux-x64, macos-arm64, windows-x64); elsewhere configure warns and stages nothing. Set
`ARCHIMEDES_SWIFTSHADER_DIR` to a directory holding a local SwiftShader build's
`vk_swiftshader_icd.json` and library to stage that instead.

## Tested Platforms

Continuously built and tested on:

- Linux (Ubuntu 24.04, Release + Debug)
- macOS 15 (AppleClang, Release)
- Windows Server 2022 (MSVC, Release)

The hosted CI runs formatting, library-only builds, full builds, an `add_subdirectory`
consumer smoke, and `ctest`, plus a Linux lane that runs the suite under the Khronos
validation layer and one under ThreadSanitizer. The runners have no GPU, so the GPU tests
run there on the staged CPU device (SwiftShader); hardware-GPU coverage comes from local
runs (Apple Silicon and Windows). A GPU test skips only for a capability its device lacks.

## Features

- Static library with public headers free of raw Vulkan types, except the opt-in
  `acmVulkanInterop.h` seam.
- Stable typed resource handles for devices, swapchains, renderers, textures, buffers,
  pipelines, descriptors, samplers, and command buffers.
- Swapchain frame loop with resize/out-of-date recovery and per-frame-in-flight resource
  indices.
- Offscreen render targets for render-to-texture, readback, and compute reads of what was
  drawn.
- Texture upload, mip generation, trilinear sampling, anisotropic sampling, storage
  images, descriptor arrays, and alpha blending.
- Vertex/index buffers, uniform buffers, dynamic uniform buffers, storage buffers, push
  constants, depth, MSAA, wireframe/wide-line state, and configurable pipeline state.
- Compute pipelines and a renderer pre-pass for compute/barriers/transitions before the
  draw pass.
- Named pipeline-state presets for default, 3D mesh, 2D sprite, and wireframe setups.
- Pooling Vulkan memory sub-allocator and deferred destruction keyed to completed queue
  submissions.
- Device preferences that rank hardware devices first and the CPU device last, or the CPU
  device first on request.
- Errors as values: factories return invalid handles with an `error()`, and recording and
  descriptor calls return `acm::Error`, `[[nodiscard]]` wherever nothing else keeps it.
- A per-instance log handler for library warnings and Vulkan debug messages, and
  `ACM_VALIDATION=1` to run any binary under the validation layer.
- Testbed examples that drive the API against live windows and real driver behavior, on a
  hardware device or the CPU device.

## Testbed

The testbed is a runnable example framework. It builds by default when Archimedes is the
top-level project.

```sh
cmake -S . -B build
cmake --build build
./build/run_testbed.sh --list
./build/run_testbed.sh ripple-mesh
```

Available examples:

- `ripple-mesh`: two windows, shared compute-deformed mesh, one renderer thread per
  window.
- `instanced-cubes`: dynamic uniform buffer offsets over a cube grid.
- `compute-texture`: compute writes a storage image in the renderer pre-pass, then the
  draw pass samples it.
- `mirror`: render-to-texture, then sample the offscreen result.
- `sprite-atlas`: descriptor array plus alpha-blended 2D sprites.
- `wireframe`: polygon-line rendering and wide lines, feature-gated.

Run a short scripted smoke test with:

```sh
TESTBED_FRAME_CAP=120 ./build/run_testbed.sh compute-texture
```

Pass `--device cpu` to run an example on the CPU device instead of the GPU:

```sh
./build/run_testbed.sh --device cpu compute-texture
```

The `run_*.sh` launchers are generated off Windows. On Windows run the binary directly,
for example `build\testbed\testbed.exe --list`; it finds its staged drivers itself.

## API Start

Include the umbrella header:

```cpp
#include <archimedes/archimedes.h>
```

Create the root objects explicitly. `Instance` and `Device` are unique owners; resources
created from them must be reset/destroyed before their owning root.

```cpp
acm::Instance instance("my-app", acm::Version{0, 1, 0});
if (!instance.valid())
	return 1;

acm::Surface surface = instance.createHeadlessSurface({800, 600});
std::vector<acm::SurfaceOption> options = instance.surfaceOptions(surface);
if (options.empty())
	return 1;

acm::Device device = instance.createDevice(options.front().device);
acm::SwapChain swapChain = device.createSwapChain(surface, options.front());
acm::Renderer renderer = device.createRenderer(swapChain);
```

Use `DeviceConfig` when a feature is mandatory rather than a soft fallback:

```cpp
acm::DeviceConfig config;
config.requiredFeatures.samplerAnisotropy = true;
acm::Device device = instance.createDevice(options.front().device, config);
```

A first draw is shaders plus a pipeline compatible with the render target. The renderer
opens dynamic rendering, sets viewport/scissor, and passes a command buffer to your draw
callback:

```cpp
std::vector<char> vertSpirv = loadSpirv("triangle.vert.spv");
std::vector<char> fragSpirv = loadSpirv("triangle.frag.spv");

acm::Shader vert = device.createShader(vertSpirv);
acm::Shader frag = device.createShader(fragSpirv);
acm::Pipeline pipeline = device.createPipeline({vert, frag}, swapChain.renderTarget(0));
if (!pipeline.valid())
	std::fprintf(stderr, "pipeline: %s\n", pipeline.error().message().c_str());

acm::Error error = renderer.render([&](acm::CommandBuffer& cmd, uint32_t frameIndex)
{
	(void)frameIndex;
	cmd.bindPipeline(pipeline);
	cmd.draw(3);
});
if (error)
	std::fprintf(stderr, "frame: %s\n", error.message().c_str());
```

Every recording call returns an `acm::Error`, and a rejected call (an invalid or stale
handle, a pipeline that does not match the target, a copy inside a rendering scope, ...)
records nothing. The command buffer also keeps the first rejection as `cmd.error()`, so a
callback can record without checking each call: `render()` returns that error after
presenting a cleared frame, and the next frame renders normally. That is why the recording
calls are the one exception to `[[nodiscard]]`: every other call that returns an
`acm::Error`, `render()` among them, warns when its result is ignored. A command buffer
keeps what is recorded into it alive until it is begun again, so a callback may record a
resource and drop it.

For texture sampling, upload CPU pixels once, bind the texture and sampler through a
descriptor set, and build the pipeline with that descriptor layout:

```cpp
acm::Texture texture = device.createTexture(acm::Format::B8G8R8A8_Unorm, {512, 512});
if (acm::Error error = texture.upload(pixels.data(), pixels.size()))
	return fail(error); // a depth texture, null pixels, or the wrong size

acm::Sampler sampler = device.createSampler();
acm::DescriptorSetLayout layout = device.createDescriptorSetLayout(1);
acm::DescriptorSet descriptors = device.createDescriptorSet(layout);
if (acm::Error error = descriptors.setTexture(0, texture, sampler))
	return fail(error); // wrong binding, element or descriptor type, or an unusable resource

acm::PipelineConfig config;
config.descriptorLayout = layout;
acm::RenderTarget target = swapChain.renderTarget(0);
acm::Pipeline textured = device.createPipeline({fullscreenVert, sampleFrag}, target, config);
```

A descriptor set keeps the texture, sampler or buffer written into it alive until that
slot is rewritten or the set is destroyed, so the caller may drop its own handles.

For compute that feeds the same frame, use the renderer pre-pass. Record compute,
barriers, and image transitions before dynamic rendering begins:

```cpp
acm::Error error = renderer.render(
	[&](acm::CommandBuffer& cmd, uint32_t frameIndex)
	{
		(void)frameIndex;
		cmd.bindComputePipeline(computePipeline);
		cmd.bindComputeDescriptorSet(computePipeline, computeDescriptors);
		cmd.dispatch(groupsX, groupsY);
		cmd.bufferBarrier(storageBuffer, acm::ShaderStage::Compute, acm::ShaderStage::Vertex);
	},
	[&](acm::CommandBuffer& cmd, uint32_t frameIndex)
	{
		(void)frameIndex;
		cmd.bindPipeline(graphicsPipeline);
		cmd.draw(vertexCount);
	});
```

One-shot work outside the frame loop goes through `device.submitSync(record)`, which
returns the first rejected call and then submits nothing.

### Diagnostics

Each instance reports to its own log handler, `InstanceConfig::logHandler`; there is no
process-wide state. It receives the library's warnings about that instance and its devices
(a requested validation layer that is missing, or a feature a device lacks, so a pipeline
or sampler falls back) and, with `InstanceConfig::debug`, every Vulkan debug-messenger
message. Failures are not logged; they are returned as `acm::Error`. The default handler
writes warnings and errors to stderr. Supply your own to route them elsewhere; it may be
called from several threads at once, and an empty handler discards everything:

```cpp
acm::InstanceConfig config;
config.logHandler = [](const acm::LogMessage& message)
{
	if (message.severity >= acm::LogSeverity::Warning)
		myLog(acm::logCategoryName(message.category), message.id, message.text);
};
acm::Instance instance("my-app", acm::Version{1, 0, 0}, config);
```

Set `ACM_VALIDATION=1` in the environment to run any binary with the Khronos validation
layer and the debug messenger on, whatever its `InstanceConfig` says;
`instance.validationEnabled()` reports whether the layer was found.

### Upgrading from earlier versions

`CommandBuffer` recording calls and the `DescriptorSet::set*` writes used to ignore invalid
input silently, and most returned `void`. They now return `acm::Error` and, when the input
is invalid, record or write nothing. `Renderer::render` and `Device::submitSync(record)`
return the first rejected call, and `submitSync` then submits nothing. `Buffer::write`
returns an error for an oversized write instead of truncating it, and `Texture::upload`
rejects a size that does not match the texture.

Every call that returns an `acm::Error`, apart from the recording calls, is now
`[[nodiscard]]`. Code that ignores a descriptor write, an upload, a buffer write, a
submission, a `render()` or an `error()` now warns, which fails a build with warnings as
errors. Check the error, or discard it with `(void)` where ignoring it is right.

The testbed examples in [testbed/src/examples/](testbed/src/examples/) are the best
working references for complete setup code.

## Tests

The Catch2 suite covers handle semantics, resource pools, Vulkan instance/device/surface
plumbing, swapchains, renderer frames, offscreen rendering/readback, textures, samplers,
vertex/index/uniform/dynamic-uniform buffers, descriptors, depth, MSAA, wireframe,
compute, storage images, multipass rendering, recording and descriptor errors, the log
hook and multi-threaded rendering. Each GPU test runs on every device kind present, and one
test checks that the same compute shader gives identical results on a hardware device and
the CPU device. With the CPU driver staged, a missing CPU device fails the suite rather
than letting it skip green. When the loader finds the validation layer, the suite runs
every instance validated and fails the test that caused a validation error.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Formatting is available through the CMake targets:

```sh
cmake --build build --target format-check
cmake --build build --target format
```

## Benchmarks

The benchmark executable exercises production API paths with Catch2 benchmarks.

```sh
cmake -S . -B build -DARCHIMEDES_BUILD_BENCHMARK=ON
cmake --build build
./build/run_bench-archimedes.sh "[fast]"
python3 bench/report.py "[fast]"
```

Benchmarks run on the top-ranked device. `bench/report.py` records its name and kind in
each JSON run, and `--compare` only compares runs from the same kind of device.

`bench/report.py` can write JSON, append to a history file, and compare against previous
runs. See [docs/TESTING.md](docs/TESTING.md#benchmarks) for the detailed benchmark workflow.
