# Known rough edges

Limitations that are true of the code today. What we might do about them, in priority
order, is in [WORK.md](../WORK.md). Remove an entry in the change that fixes it.

## Frame loop and synchronization

- **A command buffer holds what it recorded until it is begun again.** A resource dropped
  after a frame recorded it is freed only once that frame slot comes round again, and one
  recorded into a command buffer that is kept and never begun again is not freed at all.
- **Present semaphores and device idle.** The renderer destroys its present-wait semaphores
  after a device-idle wait, assuming the wait covers the presents that waited on them. The
  spec guarantees that only with `VK_EXT_swapchain_maintenance1`, which is not used.
- **A lost device can leave an acquire semaphore signalled.** If both a frame's submit and
  its fallback empty submit fail (in practice, a lost device), nothing consumes that frame
  slot's acquire semaphore.
- **Recreation is driven only by return codes.** The swapchain is rebuilt on
  `VK_ERROR_OUT_OF_DATE_KHR` or `VK_SUBOPTIMAL_KHR` (reliable on MoltenVK). There is no
  resize-flag fallback for a driver that never reports out-of-date on resize.
- **One queue.** Every renderer on a device submits through one queue and its mutex; there
  is no per-renderer queue and no async compute queue.
- **MoltenVK 1.4.1 drops a dependency chained through an idle stage.** That release
  implements barriers with Metal fences. A `CopySrc` finish (color output to transfer)
  followed by `transitionImage(TransferSrc → General)` (transfer to compute) is a valid
  chain, but with no transfer command between them a compute read ran before the drawing
  landed: 8 rounds of draw-then-read in one command buffer read earlier rounds' drawings,
  on up to every texel. archimedes records no such chain itself; to read a target in compute,
  finish it `Sampled` for `ShaderStage::Compute`. SwiftShader drains its work at every
  barrier and is unaffected. An older MoltenVK was not tried.
- **MoltenVK 1.4.1 loses the compute descriptor set across a fill.** It records
  `vkCmdFillBuffer` as a compute dispatch of its own, with the buffer to fill at Metal buffer
  index 0 (`MVKCmdFillBuffer::encode`, `MVKCmdTransfer.mm`). With Metal argument buffers, its
  default, that is also where descriptor set 0 goes, and `bindMetalResources`
  (`MVKCommandEncoderState.mm`) binds a set again only if `exists.descriptorSetData` lacks it,
  which the fill does not clear. If a dispatch before the fill bound the set in the same Metal
  encoder, one after it reads the filled buffer as its argument buffer, and none of its writes
  land. With no barrier between them this happens on any Mac, even filling a buffer the shader
  never uses. A pipeline barrier on either side of the fill hides it, by starting a new encoder,
  only where MoltenVK has a residency set (`MVKCmdPipelineBarrier::encode`): macOS 15 and a GPU of
  family Apple6 or later (`MVKDevice.mm`). `fillBuffer` therefore binds the compute set again
  after its fill, which is valid Vulkan and changes nothing elsewhere. Code that records its own
  `vkCmdFillBuffer` through `acm::interop::commandBuffer` has to do the same. Upstream, it is
  [issue 2872](https://github.com/KhronosGroup/MoltenVK/issues/2872), whose fix,
  [pull request 2873](https://github.com/KhronosGroup/MoltenVK/pull/2873), was approved but not
  merged on 2026-12-22.

## Resources

- **Texture formats and extents are not checked against the device.** `Texture` creation
  does not check that the format supports the usage it requests with optimal tiling (for
  example `R32G32B32_Sfloat` as a color attachment), nor that the extent is within
  `DeviceLimits::maxImageDimension2D`: a caller keeps to that limit itself.
- **Mipmaps are generate-on-upload only.** Levels come from a linear blit-down chain (a box
  filter, not a Kaiser or sRGB-correct downsample); the texture must be created
  `mipmapped`, with no deferred generation or regeneration; a format that cannot be blitted
  and linearly filtered gets one level; a mipmapped texture cannot be a `RenderTarget`; there
  are no partial or per-level uploads.
- **Buffers have one purpose each.** `BufferUsage` has no combined flags and each usage's
  heap is fixed: vertex and index buffers are always device-local (no host-visible or
  per-frame vertex path), uniform and readback buffers always host-visible, and
  `BufferUsage::Storage` is host-visible only (no device-local storage). Index buffers are
  32-bit only.
- **The memory allocator is simple.** Per-block first-fit (no best-fit, buddy or
  defragmentation; allocation is O(regions)), a fixed 64 MB block size, and no shrinking:
  blocks live until the device dies.
- **Uploads stall.** `Buffer::write` to device-local memory and `Texture::upload` each create
  a throwaway staging buffer and command pool and wait the queue idle: load-time tools, not
  per-frame ones.

## Pipelines, depth and descriptors

- **Fixed-function state is partial.** `BlendMode` is a two-way preset (opaque or
  src-alpha over), not arbitrary factors, and there is no depth bias or stencil state.
- **Device features are a curated bool set** (`fillModeNonSolid`, `wideLines`,
  `samplerAnisotropy`, `sampleRateShading`, `fragmentStoresAndAtomics`), and **device limits a
  curated, reported set** (`DeviceLimits`: the 2D image side, the framebuffer and viewport
  extents, the uniform and storage buffer ranges, the compute group count, the push-constant
  size). A limit cannot be required at device creation, and an extension cannot be asked for;
  either may want an enum or request model once it becomes part of negotiation.
  Shader-dependent features are not checked against the SPIR-V: a fragment shader that writes
  storage without `fragmentStoresAndAtomics`, or a vertex shader that does (there is no
  `vertexPipelineStoresAndAtomics`), is caught only by validation.
- **Push constants are one block from offset 0, checked only for size.** Every pipeline and
  stage shares it: there are no per-stage ranges and no push at an offset, so a push for one
  pipeline replaces what another reads there. The count a pipeline declares is not checked
  against its shaders' push-constant block: a shader that reads past it reads what another
  push left there, or bytes never pushed, which only validation reports. A push an external
  renderer records through `acm::interop` is not seen, and neither is what it overwrites.
- **Depth is shallow.** The format is always `D32_Sfloat` (no stencil, no capability query
  or fallback), `DepthState` covers only test, write and compare, and the depth buffer is
  cleared and discarded (`storeOp` `DONT_CARE`), so it cannot be sampled or read back.
- **Descriptors.** No input attachments. Storage images are color-only, used in `GENERAL`,
  with layout transitions recorded by hand (`CommandBuffer::transitionImage`; no automatic
  tracking). A render target's next pass waits for its finish's readers only, not for a use
  after a transition by hand. Each `DescriptorSet` owns a one-set pool (no shared pool). Per-frame buffers
  and descriptor sets are managed by callers through the renderer's frame index; there is
  no general per-frame resource abstraction.

## CPU device and platforms

- **GLFW cannot see a directly loaded CPU driver.** GLFW checks the loader's instance
  extensions before any instance exists, where a directly loaded driver is invisible. On a
  machine whose only driver is the CPU driver and whose loader ignores driver environment
  variables (an elevated Windows process with no GPU driver), `glfwCreateWindowSurface`
  therefore fails; headless rendering, offscreen rendering and compute still work on the
  CPU device. Elsewhere a windowed CPU device works, because a driver the loader discovers
  itself supplies the surface extensions GLFW checks for.
- **The CPU driver needs a loader with `VK_LUNARG_direct_driver_loading`** (Vulkan SDK
  1.3.230 or newer). The vendored loader has it; a consumer supplying an older
  `Vulkan::Loader` gets no CPU device.
- **A windowed CPU device on macOS still needs Metal** (SwiftShader presents through a
  `CAMetalLayer`); headless rendering and compute do not. SwiftShader, like MoltenVK, lacks
  `wideLines`.

## Testing and CI

- **On Windows the hardware device skips every swapchain-backed test.**
  `createHeadlessSurface` prefers `VK_EXT_headless_surface`. Since the CPU device work, the
  directly loaded SwiftShader supplies that extension, so whenever the CPU driver is loaded
  the Win32 off-screen window fallback goes unused, and the Windows hardware drivers, which
  lack the extension, cannot present to the resulting surface. The
  frame-loop, swapchain and two-thread renderer tests therefore run only on the CPU device
  there, and the testbed covers the hardware path.
- **Validation runs only where the layer is installed.** The `Linux validation` CI lane
  validates the suite on the CPU device; a machine without a validation layer runs it
  unvalidated (unless `ARCHIMEDES_TEST_VALIDATION=REQUIRE`), and benchmarks are validated
  only with `ACM_VALIDATION=1`.
- **Synchronization validation is unproven.** The lane's second pass asks for it and is
  informational; it has reported nothing, and nothing confirms the setting takes effect.
- **Sanitizers need Clang or GCC**; `ARCHIMEDES_SANITIZE` is refused with MSVC.
