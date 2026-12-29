# nw::gfx

This library manages GPU devices, buffers, textures and command submission.
For a device problem, start with the backend for your platform. For a
missing model or material, [inspect the asset in mudl](../../../tools/mudl/README.md)
and follow the [renderer](../render/README.md) first.

## Backends

- [Vulkan](backends/vulkan/vulkan_context.cpp) on Linux and Windows uses descriptor buffers
  and SPIR-V 1.6 compiled with Slang.
- [Metal](backends/metal/metal_context.mm) on Apple Silicon uses Metal 3, Tier 2 argument
  buffers and Metal Shading Language compiled from the same HLSL sources.

Both backends handle shader and pipeline resources, swapchains, offscreen
targets and command recording. Use `native_vulkan.hpp` or `native_metal.hpp`
when a caller needs a native backend handle.

## Review checklist

- Who owns each resource, and when can it be released?
- Do resize, present, resource transitions and shutdown pass validation?
- Can draws share indexed textures and use per-frame uniform allocations?
- Are backend choices explicit in the pipeline settings?
- Can the renderer handle material and scene decisions above this layer?
