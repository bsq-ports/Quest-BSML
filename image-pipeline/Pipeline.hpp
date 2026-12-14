#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace BSML::Images {
    enum class Format { RGBA32, ETC1, ETC2_RGBA };

    struct Options {
        int width, height;
        bool keepAspect = true;
        bool compress = true;
        bool mipmaps = true;
        bool firstFrameOnly = false;
    };

    struct Frame {
        int x, y, width, height;
        int delayMs;
    };

    struct Texture {
        int width = 0, height = 0;
        Format format = Format::RGBA32;
        bool mipmaps = false;
        std::vector<uint8_t> bytes;
        std::vector<Frame> frames;
    };

    // No managed references or Unity calls. Throws on invalid input.
    Texture Decode(std::span<const uint8_t> bytes, Options options);
}
