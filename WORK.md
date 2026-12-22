# Deferred work

Parked items in priority order, with enough context to pick up later. The architecture is
in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and the current limitations in
[docs/ROUGH-EDGES.md](docs/ROUGH-EDGES.md); this file is what we might do about them. Tiers
reflect value-to-effort and how likely the next real feature is to need them, not a
commitment to build everything here. The codebase's discipline is "only the necessary":
don't build down this list speculatively.

## Current suggested next work

### 1. Make synchronization validation trustworthy

The `Linux validation` and `Linux TSan` CI lanes run and pass. The validation lane's second,
informational pass asks for synchronization validation through
`VK_KHRONOS_VALIDATION_VALIDATE_SYNC`, and has reported nothing so far, but nothing confirms
the setting takes effect. Prove it with a test that provokes a known hazard, triage what a
working pass reports, then decide whether it should gate.

A known hazard is ready: the write-after-read that render targets finished for compute
fixed. A target finished `CopySrc`, transitioned to `General` and read by a compute
dispatch, then begun again in the same command buffer, may clear the texture while the
read still runs (`test_compute.cpp`'s comment records it; on Metal, with the read otherwise
ordered, rounds read later rounds' drawings). MoltenVK's dropped chain
(docs/ROUGH-EDGES.md) is valid Vulkan, so no pass reports it.

**Measured 2026-12-05** on a Mac (Apple M4 Pro), with the layer built from Khronos'
`vulkan-sdk-1.4.341.0` tag, the release `ARCHIMEDES_VULKAN_SDK` pins:

- **The setting takes effect**: the layer's own status message lists synchronization
  validation among its enables. **But it does not look at what a shader reads or writes
  through a descriptor** unless `syncval_shader_accesses_heuristic` is on as well
  (`VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC=1`). That is off by default, and
  the layer warns it can give false positives. The CI pass and
  `ARCHIMEDES_TEST_SYNC_VALIDATION` set only `validate_sync`, so neither sees a compute or
  fragment shader's access, which is most of what archimedes orders.
- **With the heuristic, the hazard is caught on the CPU device**, which cannot show it by
  running. Two sabotages of `RenderTarget.cpp` were run on `test_compute.cpp`'s case and then
  restored:
  - the begin barrier blind to the compute read gives `SYNC-HAZARD-WRITE-AFTER-READ`;
  - the finish ending at the fragment stage gives that and `SYNC-HAZARD-READ-AFTER-WRITE`.

  Without the heuristic neither is reported.
- **With the heuristic, the suite reports one hazard of its own**: *Renderer runs a compute
  pre-pass before the draw* (`test_renderer.cpp`) gives `SYNC-HAZARD-WRITE-AFTER-WRITE` on both
  devices. Each frame's dispatch writes the same storage buffer, and its only barrier runs to
  the vertex stage, so the next frame's dispatch is not ordered against it. It is a real
  hazard in the case's recording, and harmless there, since every frame writes the same
  values. Not fixed.
- **Everything else passes** on Metal and on the CPU device: 103/103 under validation, and
  under synchronization validation with and without the heuristic, but for that case.

Left: turn the heuristic on with the setting (`test/main.cpp` and the CI step), fix or accept
the pre-pass case, write the self-test, then decide whether the pass should gate.

### 2. Hardware swapchain coverage on Windows

On Windows the hardware device skips every swapchain-backed test, because the headless
surface comes from the directly loaded SwiftShader's `VK_EXT_headless_surface`, which the
Windows hardware drivers do not support. Options: let a caller (or the test helpers) ask
`createHeadlessSurface` for the off-screen Win32 window path, or build the surface per
device kind. Until then the testbed is the hardware path's only coverage there.

### 3. Pipeline state completeness

Pipeline/render-target format and sample mismatches are guarded during command recording
and surfaced through `acm::Error`; default-state presets exist, and depth has explicit
test/write/compare state. What remains is arbitrary blend factors plus depth bias and
stencil, if a real example needs them.

### 4. Upload/staging performance

`Buffer::write` and `Texture::upload` are correct but load-time oriented: staging plus a
one-shot command plus a wait. Start with persistent upload command resources or an upload
ring if streaming assets or per-frame uploads become real requirements.

### 5. Texture API completeness

Missing pieces: a format-capability check at creation (does the format support the
requested usage with optimal tiling), explicit mip regeneration, partial and per-level
uploads, renderable mipmapped textures, and better mip filtering. A natural feature area
once texture-heavy examples demand it.

## Tier A — useful once something demands it

### 1. Device-local storage buffers

`BufferUsage::Storage` is host-visible today (a shader writes it, the CPU reads it back
directly). A device-local buffer plus a readback copy would be faster for GPU-only storage,
which matters once compute does heavier work than the demo deform.

### 2. Memory allocator refinement

All in [src/vulkan/Memory.cpp](src/vulkan/Memory.cpp). Best-fit in `Block::tryAllocate`
(scan every free region for the smallest fit instead of the first; O(regions) already, so
no real cost) reduces fragmentation a little, but is only worth it if profiling shows
fragmentation. Block reclamation (track per-block used bytes and `vkFreeMemory` a block
that goes fully free, or keep one spare) matters only for long-running sessions that churn
memory.

### 3. General per-frame descriptor resources

Callers keep their own per-frame buffers and descriptor sets, indexed by the renderer
callback's fence-safe frame slot. If that pattern repeats enough to justify an abstraction,
it should support arbitrary descriptor layouts and resource types rather than
special-casing a single uniform binding.

### 4. Remove the testbed's per-frame waits

The `ripple-mesh` deform runs through `submitSync` each frame, which waits the queue idle
(for the transient command pool and the time uniform). True CPU/GPU overlap needs a
persistent compute command pool, a fence ring and a ring of the time uniform, so the main
thread can submit the next deform without waiting for the last. The barriers already handle
the GPU-side ordering; this only removes a CPU stall the demo doesn't currently feel. The
two-window example cannot use `Renderer::render(prePass, record)`, the cleaner home for
per-frame compute in a single-window app, because its two windows draw one shared mesh in
two independent submits. Separately, `instanced-cubes`, `mirror` and `wireframe` call
`Device::waitIdle()` in `onUpdate` before rewriting a single per-frame resource; a ring
indexed by `frameIndex`, as `compute-texture` uses, would remove those stalls.

### 5. Present and device-loss robustness

Use `VK_EXT_swapchain_maintenance1` present fences where available, so destroying present
semaphores no longer relies on a device-idle wait covering presents. Decide what the
renderer should do when both a frame's submit and its fallback empty submit fail (a lost
device), which today can leave that slot's acquire semaphore signalled.

## Tier B — speculative / large / explicitly deferred

### 6. Dynamic window add/remove

The example framework supports any fixed window count an example asks for (1..N). What
remains is adding and removing windows at runtime (the `App` builds its windows and
contexts once, up front). Do it if an example ever needs it.

### 7. Per-queue submission

Create the device with several queues from the family and give each `Renderer` its own,
removing the shared queue mutex. Needs a multi-queue `Device` API and a family with enough
queues; the mutex is rarely contended, so this only pays off under contention that doesn't
exist yet.

### 8. Async compute queue

A dedicated compute queue family overlapping with graphics. Advanced; blocked on the same
multi-queue `Device` work as #7.

### 9. Input attachments

A new `DescriptorType` plus subpass wiring for deferred/subpass rendering. Not on the
roadmap.

### 10. Defragmentation

Relocate live resources to compact blocks: re-create images and buffers at new offsets and
rebind everything that references them (descriptor sets, render targets). Only pays off
under real memory pressure this renderer doesn't generate. **Don't build speculatively.**

---

## Done (for reference)

- **What a recording retains is a class of its own** — `acm::RetainList<Wrappers...>`, private
  and with nothing of Vulkan's in it, beside `ResourcePool` and `DeferredDestroyQueue`. The
  argument's type picks the list it is kept in, so a recording call cannot name the wrong one.
  Taken out of `vulkan::CommandBuffer` with no change in what is held or for how long. Proved
  with no device by `test_retain_list.cpp`.
- **A collection frees a dropped chain whole** — `Device::collectGarbage` destroys each kind of
  resource before it sweeps the next, owners first, so a command buffer, the descriptor sets
  only it held and the buffers only they named go in one `waitIdle()`, where each link took a
  collection of its own. Each link still waits for every submission made before its own
  release. No destructor starts a collection any more. Asked for by lain's renderer, which
  waited three times to have one ray table on the device. Proved by `test_collection.cpp`,
  with two sabotages caught: one collection at the end of the sweep, and a link freed on its
  owner's serial.
- **Render targets finished for compute, and stage-aware transitions** —
  `RenderTargetConfig::sampledBy` names the shader stages that read a `Sampled` finish
  (fragment by default), so a target finished for `ShaderStage::Compute` barriers its drawing
  straight into compute and its next pass waits for that read before clearing;
  `transitionImage(texture, from, to, stages)` gives `General` and `ShaderReadOnly` the
  stages that use them. Found by drawing, reading in compute and drawing again in one
  command buffer: the next pass waited only for a copy (archimedes' gap), and MoltenVK 1.4.1
  dropped the copy-stage chain the read depended on. Proved by `test_compute.cpp`, on Metal
  and the CPU device, with three sabotages caught. Clean under validation and synchronization
  validation, whose pass catches two of those sabotages on the CPU device once its
  shader-accesses heuristic is on (item 1).
- **Review fixes (wave 1)** — handles read lock-free from one atomic word and pools sweep
  only what died; the deferred destroy queue collects in one ordered pass. An acquired
  frame always completes, a recording error presents a cleared frame and is returned, and
  swapchain recreation is safe while other renderers submit (present semaphores per image,
  `waitIdle` under the queue mutex). Memory blocks are split by linear and non-linear
  kind; `Texture::upload` and `Buffer::write` validate their input; the mip count is fixed
  at creation. Every recording and descriptor call returns `acm::Error`, descriptor sets
  retain what they point at, and an invalid `Device` is safe to call. Each instance's log handler carries
  the library's warnings and the debug messenger's messages (which used to go straight to
  stderr), `ACM_VALIDATION` validates any binary, and the suite fails on validation errors,
  with new validation and ThreadSanitizer CI lanes.
- **Warnings and usage checks** — `cmake/acmWarnings.cmake` (`/W4`, `-Wall -Wextra`,
  `ARCHIMEDES_WARNINGS_AS_ERRORS`, on by default for a top-level build); feature, sample-count and
  mip-chain fallbacks log a warning; buffer binds, buffer and storage-image descriptor
  writes and readback copies check usage; compute descriptor binds check layout
  compatibility.
- **CI** — `.github/workflows/ci.yml` runs clang-format, library-only and full builds plus
  `ctest` on Linux, macOS and Windows, with the `[gpu]` tests on the staged CPU device; the
  validation and TSan lanes; and an `add_subdirectory` smoke project under
  `.github/subproject-smoke`. Hardware-GPU coverage comes from local runs.
- **CPU device** — SwiftShader staged beside every runnable target and loaded directly by
  `acm::Instance` ([ADR-0001](docs/adr/0001-cpu-device-via-staged-swiftshader.md)); `[gpu]`
  tests run once per device kind.
- **Public README guide** — `README.md` is the public front door: build and integration
  commands, CI-tested platforms, feature summary, testbed examples, API sketches, tests and
  benchmarks. Depth lives in `docs/`.
- **Feature negotiation API** — `DeviceConfig` distinguishes required and optional curated
  device features. The default enables every supported known feature; an unavailable
  required feature makes `createDevice` return an invalid `Device` with an `acm::Error`.
  Proved by `test_device.cpp`.
- **Pipeline config presets** — `PipelineConfig::Default()` names the smoke-test defaults;
  `Mesh3D()`, `Sprite2D()` and `Wireframe(width)` are opt-in starting points. Proved by
  `test_pipeline_state.cpp`; `Sprite2D` and `Wireframe` are used by testbed examples.
- **Testbed example framework** — a runner (`App`) plus swappable `Example` plugins selected
  by name (`testbed <name>` / `--list`), for 1..N windows, with six examples
  ([docs/TESTING.md](docs/TESTING.md#testbed)).
- **Dynamic uniform buffers** — `DescriptorType::UniformBufferDynamic`,
  `DescriptorSet::setDynamicBuffer`, `CommandBuffer::bindDescriptorSet(.., dynamicOffset)`,
  `Device::minUniformBufferOffsetAlignment()`. Proved by `test_dynamic_uniform.cpp`.
- **Push constants** — `PipelineConfig::pushConstantBytes`, `ComputePipelineConfig`,
  `CommandBuffer::pushConstants` for a graphics or a compute pipeline, and
  `DeviceLimits::maxPushConstantsSize`. Asked for by lain's renderer, which records a capture's
  tiles into one command buffer with one descriptor set a material, pushing a view and an object
  index a draw and a tile index a dispatch. Proved by `test_pipeline.cpp`, `test_compute.cpp`,
  `test_recording_errors.cpp` and `test_device.cpp`.
- **Buffer fills** — `CommandBuffer::fillBuffer(buffer, word, stages)`, for a `Storage` buffer,
  ordered against the shader stages it names. Asked for by lain's renderer, which zeroes its sums
  between pictures and had a compute shader for it. Proved by `test_compute.cpp` and
  `test_recording_errors.cpp`. It binds the compute descriptor set again after the fill: on
  CI's macOS runner a dispatch after a fill wrote nothing, because MoltenVK 1.4.1 had lost its set
  (docs/ROUGH-EDGES.md). Reproduced on Apple Silicon by making the Metal device refuse
  MoltenVK a residency set, where the case fails every time without the second bind and passes
  with it. Of the fill's barriers, removing the one in fails the drawing case on MoltenVK with a
  residency set; removing the one out fails nothing there.
- **Sampled images** — `DescriptorType::SampledImage`, `DescriptorSet::setSampledImage` and
  `acm::interop::descriptorSet`, so an external renderer (lain's ImGui GUI) can bind a
  descriptor Archimedes owns and defers destroying. Proved by `test_descriptors.cpp`.
- **Storage images** — `DescriptorType::StorageImage`, `TextureConfig::storage`,
  `DescriptorSet::setStorageImage` and `CommandBuffer::transitionImage`. Proved by
  `test_storage_image.cpp`.
- **Compute inside the render frame** — `Renderer::render(prePass, record)` records compute,
  barriers and transitions before dynamic rendering, in the frame's command buffer. Proved
  by `test_renderer.cpp`.
- **Compute pipeline** — `acm::ComputePipeline`, `Device::createComputePipeline`,
  `bindComputePipeline` / `bindComputeDescriptorSet` / `dispatch`, `ShaderStage::Compute`,
  `Device::submitSync`. Proved by `test_compute.cpp`; the testbed deform is `mesh.comp`.
- **Wrapped pipeline barrier** — `CommandBuffer::bufferBarrier(buffer, srcStage, dstStage)`.
  Proved by `test_compute.cpp`; the testbed brackets its deform with it instead of a device
  wait-idle.
- **Multi-window** — windows sharing one `Instance` and `Device`, each with its own
  `Surface`, `SwapChain` and `Renderer` on its own thread. The core is the device's queue
  mutex serializing the one `VkQueue`, plus submission-serial deferred destruction; the rest
  is the testbed's `Scene` / `RenderWorker` split.
- **Descriptors (core)** — storage buffers, multi-stage bindings (`ShaderStage` flags) and
  descriptor arrays (`DescriptorBinding::count`).
