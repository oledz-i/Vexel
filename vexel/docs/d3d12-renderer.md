# Vexel D3D12 renderer plan

Vexel runs one renderer: Direct3D 12, native on Xbox. It replaces Vita3K's Vulkan and
OpenGL backends for the Xbox build. The Vulkan backend in `vita3k/renderer/src/vulkan`
(about 13,600 lines) is the reference: same inputs (GXM commands from the core), same
outputs (Vita frames), different API.

## How a Vita frame gets to the TV

```
game (GXM calls) -> core command queue -> renderer backend (D3D12)
   -> Vita render targets (surface cache) -> frame texture
   -> Vexel app: upscaler (FSR 1 / bilinear / nearest) -> swapchain
```

The Vexel app owns the D3D12 device and swapchain. The backend gets the device and a
command queue from the app, renders into textures, and hands the finished frame back.
Nothing else in the app has to change when the core starts producing frames.

## Pieces, mapped from the Vulkan backend

| Vulkan file | D3D12 piece | Notes |
| --- | --- | --- |
| `renderer.cpp`, `creation.cpp` | `d3d12/state.cpp` | device from the app, queues, frame pacing, `renderer::State` overrides |
| `context.cpp` | `d3d12/context.cpp` | per-scene command lists, descriptor heaps, upload ring buffers |
| `pipeline_cache.cpp` | `d3d12/pipeline_cache.cpp` | PSOs keyed by GXM state; on-disk PSO library (`ID3D12PipelineLibrary`) for no-hitch reloads |
| `gxm_to_vulkan.cpp` | `d3d12/gxm_to_d3d12.cpp` | GXM formats/blend/depth/stencil/cull to D3D12 + DXGI |
| `surface_cache.cpp` | `d3d12/surface_cache.cpp` | render targets by address, surface sync (needed by Danganronpa) |
| `texture.cpp` | `d3d12/texture.cpp` | uploads; swizzle/tile decoding stays in the shared `renderer/texture` code |
| `scene.cpp` | `d3d12/scene.cpp` | draws, vertex streams, index/triangle-fan conversion |
| `sync_state.cpp` | `d3d12/sync_state.cpp` | dynamic state (viewport, scissor, stencil ref) |
| `screen_renderer.cpp`, `screen_filters.cpp` | Vexel app | presenting and FSR 1 live in the app, once, for every game |
| `overlay_renderer.cpp` | Vexel app | menus and overlays are already drawn by the app |

Shaders: the core already turns GXM shaders into SPIR-V (`vita3k/shader`). The D3D12 path
adds SPIR-V -> HLSL with SPIRV-Cross (already a submodule; enable its HLSL target) and
compiles with `D3DCompile` (shipped in the package) at shader model 5.1, on background
threads with an on-disk cache, so a shader is never compiled twice.

## Milestones

1. Core boots on Xbox: firmware install, decrypting dumps, games load and run their CPU
   side with the renderer drawing nothing. (Core library is built in CI now.)
2. First picture: clears, render targets and the frame handed to the app (2D games:
   Undertale, VitaShell).
3. Shaders and textures: SPIR-V -> HLSL, texture formats, samplers (Minecraft, Persona 4 Golden).
4. Surface sync and render-target copies (Danganronpa series, Gravity Rush).
5. Speed: PSO library, async shader compiles, upload rings, resolution scaling, FSR.
