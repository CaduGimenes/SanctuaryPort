# AMD FidelityFX API headers

The FidelityFX API headers (`ffx_api.h`, `ffx_api_loader.h`, `ffx_api_types.h`,
`ffx_upscale.h`, `vk/ffx_api_vk.h`) from AMD's FidelityFX SDK 2.4.0 (upscaler 4.1.2), added in
PR #144 for `gpu/shadps4/video_core/renderer_vulkan/vk_fsr412.cpp`. MIT license: `LICENSE.txt`.

One local change: `FFX_API_ENTRY` is `__declspec(dllexport)` only on Windows (GCC and Clang on
Linux reject it); the game calls the loader through function pointers.

Only headers are here. The runtime (`amd_fidelityfx_loader_vk.dll`,
`amd_fidelityfx_upscaler_vk.dll`) is AMD's binary release of the SDK (GPUOpen): players put it next
to the game themselves; it is not in this repository or the release packages.
