// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/vk_fsr412.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <tuple>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WINDOWS
#define _WINDOWS
#endif
#include <windows.h>
#ifndef LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
#define LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x00000100
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

#include "ffx_api.h"
#include "ffx_api_types.h"
#include "ffx_upscale.h"
#include "vk/ffx_api_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

namespace {

struct ApiFunctions {
    PfnFfxCreateContext CreateContext = nullptr;
    PfnFfxDestroyContext DestroyContext = nullptr;
    PfnFfxConfigure Configure = nullptr;
    PfnFfxQuery Query = nullptr;
    PfnFfxDispatch Dispatch = nullptr;

    [[nodiscard]] bool Valid() const noexcept {
        return CreateContext && DestroyContext && Query && Dispatch;
    }
};

std::string ToLower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool ContainsInsensitive(const char* haystack, const char* needle) {
    if (!haystack || !needle || !needle[0]) {
        return false;
    }
    return ToLower(haystack).find(ToLower(needle)) != std::string::npos;
}

/// Extracts the first `major.minor.patch` (or `major.minor`) version tuple found in a provider name.
std::tuple<int, int, int> ParseVersionTuple(const char* name) {
    if (!name) {
        return {0, 0, 0};
    }
    const std::string s(name);
    for (size_t i = 0; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) {
            continue;
        }
        int major = 0, minor = 0, patch = 0;
        if (std::sscanf(s.c_str() + i, "%d.%d.%d", &major, &minor, &patch) >= 2 && major >= 1 &&
            major <= 99) {
            return {major, minor, patch};
        }
    }
    return {0, 0, 0};
}

bool IsFsr4Provider(const char* name, uint64_t version_id) {
    const auto [maj, min, patch] = ParseVersionTuple(name);
    if (maj >= 4) {
        return true;
    }
    if (ContainsInsensitive(name, "fsr 4") || ContainsInsensitive(name, "fsr4")) {
        return true;
    }
    // FFX_UPSCALER_MAKE_VERSION puts major in bits [22..31], if encoded in versionId.
    const uint64_t encoded_major = (version_id >> 22) & 0x3ffu;
    return maj == 0 && encoded_major >= 4 && encoded_major <= 16;
}

bool IsLiteProvider(const char* name) {
    return ContainsInsensitive(name, "lite");
}

struct SelectedProvider {
    uint64_t version_id = 0;
    std::string name;
    bool found = false;
};

SelectedProvider SelectBestProvider(const std::vector<uint64_t>& ids,
                                    const std::vector<const char*>& names, bool prefer_lite) {
    const char* force_substr = std::getenv("SANCTUARY_FSR4_VERSION");
    if (force_substr && force_substr[0]) {
        for (size_t i = 0; i < ids.size(); ++i) {
            if (ContainsInsensitive(names[i], force_substr)) {
                return {ids[i], names[i] ? names[i] : "", true};
            }
        }
    }

    const char* allow_fsr3_env = std::getenv("SANCTUARY_FSR4_ALLOW_FSR3");
    const bool allow_fsr3 = allow_fsr3_env && allow_fsr3_env[0] == '1';

    int best_tier = -1;
    std::tuple<int, int, int> best_ver{0, 0, 0};
    uint64_t best_id = 0;
    std::string best_name;

    for (size_t i = 0; i < ids.size(); ++i) {
        const char* pname = names[i] ? names[i] : "";
        const bool is_fsr4 = IsFsr4Provider(pname, ids[i]);
        if (!is_fsr4 && !allow_fsr3) {
            continue;
        }
        const bool is_lite = IsLiteProvider(pname);
        int tier = 0;
        if (is_fsr4) {
            tier = (is_lite == prefer_lite) ? 3 : 2;
        } else {
            tier = 1;
        }
        const auto ver = ParseVersionTuple(pname);
        if (tier > best_tier || (tier == best_tier && ver > best_ver) ||
            (tier == best_tier && ver == best_ver && ids[i] > best_id)) {
            best_tier = tier;
            best_ver = ver;
            best_id = ids[i];
            best_name = pname;
        }
    }

    if (best_tier < 0) {
        return {};
    }
    return {best_id, best_name, true};
}

FfxApiResource MakeVkResource(vk::Image image, vk::Format format, u32 width, u32 height,
                              bool is_depth, bool is_uav) {
    FfxApiResourceDescription desc{};
    desc.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    desc.format = ffxApiGetSurfaceFormatVK(VkFormat(format));
    desc.width = width;
    desc.height = height;
    desc.depth = 1;
    desc.mipCount = 1;
    desc.flags = FFX_API_RESOURCE_FLAGS_NONE;
    desc.usage = FFX_API_RESOURCE_USAGE_READ_ONLY;
    if (is_depth) {
        desc.usage |= FFX_API_RESOURCE_USAGE_DEPTHTARGET;
    }
    if (is_uav) {
        desc.usage |= FFX_API_RESOURCE_USAGE_UAV;
    }
    const uint32_t state =
        is_uav ? FFX_API_RESOURCE_STATE_UNORDERED_ACCESS : FFX_API_RESOURCE_STATE_COMPUTE_READ;
    return ffxApiGetResourceVK(reinterpret_cast<void*>(VkImage(image)), desc, state);
}

} // namespace

struct Fsr412Upscaler::Impl {
    const Instance& instance;
    Scheduler& scheduler;
#ifdef _WIN32
    HMODULE loader_mod = nullptr;
#else
    void* loader_mod = nullptr;
#endif
    ApiFunctions api{};
    bool loader_checked = false;
    ffxContext context = nullptr;
    u32 out_width = 0, out_height = 0;
    bool ctx_auto_exposure = true;
    bool ctx_lite = false;
    std::string problem;
    bool fatal = false;
    std::string active_provider;

    Impl(const Instance& instance_, Scheduler& scheduler_)
        : instance{instance_}, scheduler{scheduler_} {}

    ~Impl() {
        DestroyContext(false);
        UnloadLoader();
    }

    void Fail(std::string reason, bool permanent) {
        if (problem != reason) {
            std::printf("Upscaler: FSR 4.1.2 unavailable: %s\n", reason.c_str());
        }
        problem = std::move(reason);
        fatal |= permanent;
    }

    void UnloadLoader() {
#ifdef _WIN32
        if (loader_mod) {
            FreeLibrary(loader_mod);
            loader_mod = nullptr;
        }
#else
        if (loader_mod) {
            dlclose(loader_mod);
            loader_mod = nullptr;
        }
#endif
        api = {};
    }

    bool EnsureLoader() {
        if (api.Valid()) {
            return true;
        }
        if (loader_checked) {
            return false;
        }
        loader_checked = true;

#ifdef _WIN32
        // SANCTUARY_FFX_LOADER_VK (a path the player chose), else the executable's folder (or its
        // bin\ folder). Never the current directory or PATH: the loader's own dependencies
        // (amd_fidelityfx_upscaler_vk.dll) come from its folder and System32 only.
        const auto try_load = [&](const std::string& path) -> HMODULE {
            if (path.empty()) {
                return nullptr;
            }
            return LoadLibraryExA(path.c_str(), nullptr,
                                  LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        };
        if (const char* env = std::getenv("SANCTUARY_FFX_LOADER_VK"); env && env[0]) {
            // The search flags need a full path; a relative one is loaded as the player gave it.
            loader_mod = try_load(env);
            if (!loader_mod) {
                loader_mod = LoadLibraryA(env);
            }
        }
        if (!loader_mod) {
            char exe_path[MAX_PATH]{};
            const DWORD length = GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
            if (length > 0 && length < MAX_PATH) {
                std::string dir(exe_path, length);
                if (const size_t slash = dir.find_last_of("\\/"); slash != std::string::npos) {
                    dir.resize(slash + 1);
                    loader_mod = try_load(dir + "amd_fidelityfx_loader_vk.dll");
                    if (!loader_mod) {
                        loader_mod = try_load(dir + "bin\\amd_fidelityfx_loader_vk.dll");
                    }
                }
            }
        }
        if (!loader_mod) {
            Fail("missing amd_fidelityfx_loader_vk.dll next to the game (AMD FidelityFX SDK "
                 "2.4+, GPUOpen)",
                 true);
            return false;
        }
        api.CreateContext =
            reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(loader_mod, "ffxCreateContext"));
        api.DestroyContext =
            reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(loader_mod, "ffxDestroyContext"));
        api.Configure =
            reinterpret_cast<PfnFfxConfigure>(GetProcAddress(loader_mod, "ffxConfigure"));
        api.Query = reinterpret_cast<PfnFfxQuery>(GetProcAddress(loader_mod, "ffxQuery"));
        api.Dispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(loader_mod, "ffxDispatch"));
#else
        // AMD ships the FidelityFX loader for Windows only: here it is loaded only from a path
        // the player gives (SANCTUARY_FFX_LOADER_VK) or the executable's folder, never from the
        // current directory or the library path.
        const auto try_load = [&](const std::string& path) -> void* {
            return path.empty() ? nullptr : dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        };
        if (const char* env = std::getenv("SANCTUARY_FFX_LOADER_VK"); env && env[0]) {
            loader_mod = try_load(env);
        }
        if (!loader_mod) {
            char exe_path[4096]{};
            const ssize_t length = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
            if (length > 0) {
                std::string dir(exe_path, size_t(length));
                if (const size_t slash = dir.rfind('/'); slash != std::string::npos) {
                    dir.resize(slash + 1);
                    loader_mod = try_load(dir + "libamd_fidelityfx_loader_vk.so");
                }
            }
        }
        if (!loader_mod) {
            Fail("no FidelityFX loader (AMD ships it for Windows only)", true);
            return false;
        }
        api.CreateContext =
            reinterpret_cast<PfnFfxCreateContext>(dlsym(loader_mod, "ffxCreateContext"));
        api.DestroyContext =
            reinterpret_cast<PfnFfxDestroyContext>(dlsym(loader_mod, "ffxDestroyContext"));
        api.Configure = reinterpret_cast<PfnFfxConfigure>(dlsym(loader_mod, "ffxConfigure"));
        api.Query = reinterpret_cast<PfnFfxQuery>(dlsym(loader_mod, "ffxQuery"));
        api.Dispatch = reinterpret_cast<PfnFfxDispatch>(dlsym(loader_mod, "ffxDispatch"));
#endif
        if (!api.Valid()) {
            UnloadLoader();
            Fail("amd_fidelityfx_loader_vk exports are incomplete", true);
            return false;
        }
        return true;
    }

    void DestroyContext(bool recording) {
        if (!context) {
            return;
        }
        if (recording) {
            scheduler.WaitSubmitted();
        } else {
            scheduler.Finish();
        }
        api.DestroyContext(&context, nullptr);
        context = nullptr;
        out_width = out_height = 0;
    }

    bool EnsureContext(u32 ow, u32 oh, bool auto_exposure, bool prefer_lite) {
        if (context && out_width == ow && out_height == oh &&
            ctx_auto_exposure == auto_exposure && ctx_lite == prefer_lite) {
            return true;
        }
        DestroyContext(true);
        if (!EnsureLoader()) {
            return false;
        }

        VkDeviceContext vk_dev{};
        vk_dev.vkDevice = VkDevice(instance.GetDevice());
        vk_dev.vkPhysicalDevice = VkPhysicalDevice(instance.GetPhysicalDevice());
        vk_dev.vkDeviceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr;

        uint64_t version_count = 0;
        ffxQueryDescGetVersions q_count{};
        q_count.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        q_count.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        q_count.device = &vk_dev;
        q_count.outputCount = &version_count;
        const ffxReturnCode_t qrc = api.Query(nullptr, &q_count.header);

        SelectedProvider chosen{};
        if (qrc == FFX_API_RETURN_OK && version_count > 0) {
            std::vector<uint64_t> ids(version_count, 0);
            std::vector<const char*> names(version_count, nullptr);
            ffxQueryDescGetVersions q_list = q_count;
            q_list.versionIds = ids.data();
            q_list.versionNames = names.data();
            if (api.Query(nullptr, &q_list.header) == FFX_API_RETURN_OK) {
                for (uint64_t i = 0; i < version_count; ++i) {
                    std::printf("Upscaler: FidelityFX VK provider[%llu]: %s (0x%llx)\n",
                                static_cast<unsigned long long>(i),
                                names[i] ? names[i] : "?",
                                static_cast<unsigned long long>(ids[i]));
                }
                chosen = SelectBestProvider(ids, names, prefer_lite);
            }
        }
        if (!chosen.found) {
            Fail("no FSR 4.x Vulkan provider found (check amd_fidelityfx_upscaler_vk.dll or GPU "
                 "driver)",
                 true);
            return false;
        }

        ffxOverrideVersion override_desc{};
        override_desc.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
        override_desc.versionId = chosen.version_id;

        ffxCreateContextDescUpscaleVersion ver_desc{};
        ver_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
        ver_desc.header.pNext = &override_desc.header;
        ver_desc.version = FFX_UPSCALER_VERSION;

        ffxCreateBackendVKDesc backend_desc{};
        backend_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        backend_desc.header.pNext = &ver_desc.header;
        backend_desc.deviceContext = vk_dev;

        ffxCreateContextDescUpscale create_desc{};
        create_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        create_desc.header.pNext = &backend_desc.header;
        create_desc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE;
        if (auto_exposure) {
            create_desc.flags |= FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
        }
        create_desc.maxRenderSize = {ow, oh};
        create_desc.maxUpscaleSize = {ow, oh};

        const ffxReturnCode_t crc = api.CreateContext(&context, &create_desc.header, nullptr);
        if (crc != FFX_API_RETURN_OK || !context) {
            Fail("ffxCreateContext failed (" + std::to_string(crc) + ") for " + chosen.name, true);
            context = nullptr;
            return false;
        }

        ffxQueryGetProviderVersion prov{};
        prov.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        if (api.Query(&context, &prov.header) == FFX_API_RETURN_OK && prov.versionName) {
            active_provider = prov.versionName;
        } else {
            active_provider = chosen.name;
        }

        out_width = ow;
        out_height = oh;
        ctx_auto_exposure = auto_exposure;
        ctx_lite = prefer_lite;
        std::printf("Upscaler: FSR 4.1.2 Vulkan active -> %s (0x%llx), output %ux%u\n",
                    active_provider.c_str(), static_cast<unsigned long long>(chosen.version_id),
                    ow, oh);
        return true;
    }

    bool Record(const Frame& f) {
        if (fatal) {
            return false;
        }
        const char* lite_env = std::getenv("SANCTUARY_FSR4_LITE");
        const bool prefer_lite =
            f.prefer_lite || (lite_env && lite_env[0] == '1');

        if (!EnsureContext(f.output.width, f.output.height, f.auto_exposure, prefer_lite)) {
            return false;
        }

        ffxDispatchDescUpscale d{};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        d.commandList = reinterpret_cast<void*>(VkCommandBuffer(f.cmdbuf));
        // The callers pass each image's real format (the scene depth is often D32S8); the
        // fallbacks are only for a caller that leaves one out.
        const auto format_of = [](const Image& image, vk::Format fallback) {
            return image.format != vk::Format::eUndefined ? image.format : fallback;
        };
        d.color = MakeVkResource(f.color.image, format_of(f.color, vk::Format::eR16G16B16A16Sfloat),
                                 f.color.width, f.color.height, false, false);
        d.depth = MakeVkResource(f.depth.image, format_of(f.depth, vk::Format::eD32Sfloat),
                                 f.depth.width, f.depth.height, true, false);
        d.motionVectors =
            MakeVkResource(f.motion.image, format_of(f.motion, vk::Format::eR16G16Sfloat),
                           f.motion.width, f.motion.height, false, false);
        d.output = MakeVkResource(f.output.image, format_of(f.output, vk::Format::eR16G16B16A16Sfloat),
                                  f.output.width, f.output.height, false, true);
        d.jitterOffset = {f.jitter[0], f.jitter[1]};
        d.motionVectorScale = {1.0f, 1.0f};
        d.renderSize = {f.render_width, f.render_height};
        d.upscaleSize = {f.output.width, f.output.height};
        d.enableSharpening = f.sharpen && f.sharpness > 0.0f;
        d.sharpness = f.sharpness;
        d.frameTimeDelta = f.frame_ms;
        d.preExposure = 1.0f;
        d.reset = f.reset;
        d.cameraNear = f.near_plane;
        d.cameraFar = f.far_plane;
        d.cameraFovAngleVertical = f.vertical_fov;
        d.viewSpaceToMetersFactor = 1.0f;
        d.flags = 0;

        const ffxReturnCode_t rc = api.Dispatch(&context, &d.header);
        if (rc != FFX_API_RETURN_OK) {
            Fail("ffxDispatch failed (" + std::to_string(rc) + ")", false);
            return false;
        }
        problem.clear();
        return true;
    }
};

Fsr412Upscaler::Fsr412Upscaler(const Instance& instance, Scheduler& scheduler)
    : impl{std::make_unique<Impl>(instance, scheduler)} {}

Fsr412Upscaler::~Fsr412Upscaler() = default;

bool Fsr412Upscaler::Record(const Frame& frame) {
    return impl->Record(frame);
}

const char* Fsr412Upscaler::Problem() const noexcept {
    return impl->problem.empty() ? nullptr : impl->problem.c_str();
}

bool Fsr412Upscaler::Fatal() const noexcept {
    return impl->fatal;
}

} // namespace Vulkan
