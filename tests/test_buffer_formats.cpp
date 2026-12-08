// SPDX-License-Identifier: GPL-2.0-or-later
// Stale or garbage V#/T# formats must not stop the game (issues #128 #136 #146: "MapNumberConversion:
// Unreachable code! data_fmt = 0 / 47 / 62", exit code 23). No game or Vulkan device required.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "common/logging/log.h"
#include "video_core/amdgpu/pixel_format.h"
#include "video_core/amdgpu/resource.h"

void assert_fail_impl() {
    std::abort();
}
void unreachable_impl() {
    std::abort();
}
namespace Common::Log {
bool ShouldLog(Level) {
    return false;
}
void Write(std::string_view, Level, const char*, int, const char*, std::string&&) {}
} // namespace Common::Log

using namespace AmdGpu;

int main() {
#ifdef _WIN32
    _set_error_mode(_OUT_TO_STDERR);
#endif
    // The formats from the three crash logs, with SnormNz: no conversion instead of an abort.
    for (const u32 fmt : {0u, 47u, 62u, 63u, 41u, 9u}) {
        assert(MapNumberConversion(NumberFormat::SnormNz, DataFormat(fmt)) ==
               NumberConversion::None);
    }
    // Legit SnormNz formats keep their conversion.
    assert(MapNumberConversion(NumberFormat::SnormNz, DataFormat::Format8_8_8_8) ==
           NumberConversion::Sint8ToSnormNz);
    assert(MapNumberConversion(NumberFormat::SnormNz, DataFormat::Format16_16) ==
           NumberConversion::Sint16ToSnormNz);

    // Same through the descriptors the specialization reads on every draw.
    Buffer buffer{};
    buffer.num_format = u32(NumberFormat::SnormNz);
    for (const u32 fmt : {0u, 47u, 62u}) {
        buffer.data_format = fmt;
        assert(buffer.GetNumberConversion() == NumberConversion::None);
    }
    Image image{};
    image.num_format = u32(NumberFormat::SnormNz);
    for (const u32 fmt : {0u, 47u, 62u}) {
        image.data_format = fmt;
        assert(image.GetNumberConversion() == NumberConversion::None);
    }

    // What the buffer lowering can read; everything else is read as a null buffer.
    const auto lowerable = [](DataFormat d, NumberFormat n) {
        return IsLowerableBufferFormat(RemapDataFormat(d), RemapNumberFormat(n, d));
    };
    assert(lowerable(DataFormat::FormatInvalid, NumberFormat::SnormNz));
    assert(lowerable(DataFormat::Format8_8_8_8, NumberFormat::Unorm));
    assert(lowerable(DataFormat::Format8_8_8_8, NumberFormat::SnormNz));
    assert(lowerable(DataFormat::Format16_16, NumberFormat::Float));
    assert(lowerable(DataFormat::Format32_32_32_32, NumberFormat::Float));
    assert(lowerable(DataFormat::Format32, NumberFormat::Unorm));
    assert(lowerable(DataFormat::Format10_11_11, NumberFormat::Float));
    assert(lowerable(DataFormat::Format2_10_10_10, NumberFormat::Uscaled));
    assert(!lowerable(DataFormat::FormatFmask8_S2_F2, NumberFormat::SnormNz));
    assert(!lowerable(DataFormat::Format32_As_8_8, NumberFormat::SnormNz));
    assert(!lowerable(DataFormat::FormatBc1, NumberFormat::Unorm));
    assert(!lowerable(DataFormat::Format8_8_8_8, NumberFormat::Srgb));
    assert(!lowerable(DataFormat::Format32, NumberFormat::Snorm));
    assert(!lowerable(DataFormat::Format10_11_11, NumberFormat::Unorm));
    assert(!lowerable(DataFormat(15), NumberFormat::Float));

    std::puts("buffer-formats-test: ok");
    return 0;
}
