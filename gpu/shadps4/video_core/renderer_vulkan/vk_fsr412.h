// SPDX-License-Identifier: GPL-2.0-or-later
// sanctuary: FSR 4.1.2 (including Lite model for Steam Deck / handhelds / iGPUs) through
// AMD's official FidelityFX SDK v2.4+ Vulkan API (amd_fidelityfx_loader_vk.dll +
// amd_fidelityfx_upscaler_vk.dll or the newest driver-installed provider).

#pragma once

#include <array>
#include <memory>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

class Instance;
class Scheduler;

class Fsr412Upscaler {
public:
    Fsr412Upscaler(const Instance& instance, Scheduler& scheduler);
    ~Fsr412Upscaler();

    struct Image {
        vk::Image image;
        vk::ImageView view;
        u32 width, height;
        vk::Format format = vk::Format::eUndefined; ///< the image's real format
    };

    struct Frame {
        vk::CommandBuffer cmdbuf;
        Image color, depth, motion, output;
        u32 render_width, render_height;
        int preset; ///< SanctuarySettings::Preset
        bool prefer_lite = false;
        std::array<float, 2> jitter{};
        float frame_ms = 16.6f;
        float near_plane = 0.05f;
        float far_plane = 3000.0f;
        float vertical_fov = 0.75f;
        float sharpness = 0.0f;
        bool sharpen = false;
        bool reset = false;
        bool auto_exposure = true;
    };

    /// Records FSR 4.1.2 into `frame.cmdbuf`. Returns false if the FidelityFX Vulkan loader/DLL
    /// or a compatible FSR 4.x provider is unavailable.
    bool Record(const Frame& frame);

    [[nodiscard]] const char* Problem() const noexcept;
    [[nodiscard]] bool Fatal() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace Vulkan
