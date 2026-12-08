# AMD FidelityFX SDK API Headers

Vendored MIT-licensed C API headers from [GPUOpen-LibrariesAndSDKs/FidelityFX-SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK):

- **Tag / Version:** `v2.4.0` (FFX Upscaler `4.1.2`)
- **Commit:** `7539ae8b6568ad29ed78a753404351daf3b5cca7`
- **Files:** `ffx_api.h`, `ffx_api_types.h`, `ffx_api_loader.h`, `ffx_upscale.h`, `vk/ffx_api_vk.h`

Local adjustments:
- `ffx_api.h`: `FFX_API_ENTRY` is guarded so non-Windows compilers do not reject `__declspec(dllexport)`.
- `ffx_upscale.h`: `#include` paths adjusted for the flat `ffx_api/` directory.

No AMD binary DLLs are bundled here. On Windows, users supply `amd_fidelityfx_loader_vk.dll` and `amd_fidelityfx_upscaler_vk.dll` from the FidelityFX SDK v2.4+ release next to `sanctuary-probe.exe` (or rely on a compatible driver-installed provider).
