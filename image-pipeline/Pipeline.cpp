#include "Pipeline.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>

#include "EasyGifReader.h"
#include "ProcessRGB.hpp"
#include <avif/avif.h>
#include <webp/demux.h>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 8192
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>

namespace BSML::Images {
namespace {
    using Bytes = std::vector<uint8_t>;
    constexpr int maxPixels = 4096 * 4096;
    constexpr int maxFrames = 512;

    void require(bool ok, const char* message) {
        if (!ok) throw std::runtime_error(message);
    }

    void checkSize(int w, int h) {
        require(w > 0 && h > 0 && w <= 8192 && h <= 8192 && w <= maxPixels / h, "image too large");
    }

    void resize(const uint8_t* src, int w, int h, uint8_t* dst, int dw, int dh, int stride) {
        if (w == dw && h == dh) {
            for (int y = 0; y < h; ++y)
                std::memcpy(dst + y * stride, src + y * w * 4, w * 4);
            return;
        }
        require(stbir_resize_uint8_srgb(src, w, h, 0, dst, dw, dh, stride, STBIR_RGBA), "resize failed");
    }

    // One padded canvas per animation. Frames are composited by their codec before
    // resizing. Align tiles to ETC blocks so neighbours never share a block.
    struct Canvas {
        Texture result;
        Bytes pixels;
        int width, height, cols, tileW, tileH, pad;

        Canvas(int w, int h, int count, Options opt) {
            checkSize(w, h);
            require(count > 0 && count <= maxFrames, "invalid frame count");
            width = std::min(w, opt.width);
            height = std::min(h, opt.height);
            if (opt.keepAspect) {
                double ratio = std::min(double(width) / w, double(height) / h);
                width = std::max(1, int(std::round(w * ratio)));
                height = std::max(1, int(std::round(h * ratio)));
            }
            pad = count > 1 ? 1 : 0;
            tileW = pad ? (width + 5) & ~3 : width;
            tileH = pad ? (height + 5) & ~3 : height;
            int maxCols = 4096 / tileW, maxRows = 4096 / tileH;
            require(maxCols * maxRows >= count, "animation exceeds 4096 atlas limit");
            cols = std::clamp(int(std::ceil(std::sqrt(double(count) * tileH / tileW))),
                              (count + maxRows - 1) / maxRows, std::min(count, maxCols));
            result.width = cols * tileW;
            result.height = ((count + cols - 1) / cols) * tileH;
            // Mips of a packed atlas would blend adjacent frames.
            result.mipmaps = count == 1 && opt.mipmaps;
            pixels.resize(result.width * result.height * 4);
        }

        void add(const uint8_t* rgba, int w, int h, int ms) {
            checkSize(w, h);
            int i = int(result.frames.size());
            int x = (i % cols) * tileW + pad, y = (i / cols) * tileH + pad;
            require(y + height <= result.height, "unexpected extra frame");
            result.frames.push_back({x, y, width, height, ms});
            int stride = result.width * 4;
            auto bottom = pixels.data() + y * stride + x * 4;
            // Unity starts with the bottom row. A negative output stride avoids a second flip.
            resize(rgba, w, h, bottom + (height - 1) * stride, width, height, -stride);
            if (!pad) return;
            for (int row = 0; row < height; ++row) {
                auto p = bottom + row * stride;
                std::memcpy(p - 4, p, 4);
                for (int j = width; j < tileW - 1; ++j)
                    std::memcpy(p + j * 4, p + (width - 1) * 4, 4);
            }
            std::memcpy(bottom - stride - 4, bottom - 4, tileW * 4);
            for (int row = height; row < tileH - 1; ++row)
                std::memcpy(bottom + row * stride - 4, bottom + (height - 1) * stride - 4, tileW * 4);
        }
    };

    Canvas decodeFrames(std::span<const uint8_t> bytes, Options opt) {
        auto data = bytes.data();
        auto size = bytes.size();
        if (size >= 12 && !std::memcmp(data, "RIFF", 4) && !std::memcmp(data + 8, "WEBP", 4)) {
            WebPBitstreamFeatures features{};
            require(WebPGetFeatures(data, size, &features) == VP8_STATUS_OK, "bad WebP header");
            checkSize(features.width, features.height);
            WebPData input{data, size};
            std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)> decoder(
                WebPAnimDecoderNew(&input, nullptr), WebPAnimDecoderDelete);
            WebPAnimInfo info{};
            require(decoder && WebPAnimDecoderGetInfo(decoder.get(), &info), "bad WebP");
            unsigned frames = opt.firstFrameOnly ? 1u : info.frame_count;
            Canvas canvas(info.canvas_width, info.canvas_height, frames, opt);
            int prev = 0;
            for (unsigned i = 0; i < frames; ++i) {
                uint8_t* frame;
                int timestamp;
                require(WebPAnimDecoderGetNext(decoder.get(), &frame, &timestamp), "bad WebP frame");
                canvas.add(frame, info.canvas_width, info.canvas_height, timestamp - prev);
                prev = timestamp;
            }
            return canvas;
        }

        if (size >= 10 && !std::memcmp(data, "GIF8", 4)) {
            checkSize(data[6] | data[7] << 8, data[8] | data[9] << 8);
            try {
                auto gif = EasyGifReader::openMemory(data, size);
                Canvas canvas(gif.width(), gif.height(), opt.firstFrameOnly ? 1 : gif.frameCount(), opt);
                for (const auto& frame : gif) {
                    canvas.add(reinterpret_cast<const uint8_t*>(frame.pixels()), frame.width(),
                               frame.height(), frame.rawDuration().milliseconds());
                    if (opt.firstFrameOnly) break;
                }
                return canvas;
            } catch (EasyGifReader::Error) {
                throw std::runtime_error("bad GIF");
            }
        }

        avifROData input{data, size};
        if (avifPeekCompatibleFileType(&input)) {
            std::unique_ptr<avifDecoder, decltype(&avifDecoderDestroy)> decoder(avifDecoderCreate(), avifDecoderDestroy);
            require(bool(decoder), "AVIF allocation failed");
            decoder->maxThreads = 1;
            decoder->imageSizeLimit = maxPixels;
            decoder->imageDimensionLimit = 8192;
            decoder->imageCountLimit = maxFrames;
            require(avifDecoderSetIOMemory(decoder.get(), data, size) == AVIF_RESULT_OK &&
                    avifDecoderParse(decoder.get()) == AVIF_RESULT_OK, "bad AVIF");
            auto image = decoder->image;
            int frames = opt.firstFrameOnly ? 1 : decoder->imageCount;
            Canvas canvas(image->width, image->height, frames, opt);
            Bytes rgba(image->width * image->height * 4);
            for (int i = 0; i < frames; ++i) {
                require(avifDecoderNextImage(decoder.get()) == AVIF_RESULT_OK, "bad AVIF frame");
                avifRGBImage rgb{};
                avifRGBImageSetDefaults(&rgb, image);
                rgb.depth = 8;
                rgb.format = AVIF_RGB_FORMAT_RGBA;
                rgb.rowBytes = image->width * 4;
                require(size_t(rgb.rowBytes) * image->height == rgba.size(), "AVIF size change");
                rgb.pixels = rgba.data();
                require(avifImageYUVToRGB(image, &rgb) == AVIF_RESULT_OK, "AVIF conversion failed");
                canvas.add(rgb.pixels, image->width, image->height,
                           int(std::clamp(decoder->imageTiming.duration * 1000., 0., 600000.) + 0.5));
            }
            return canvas;
        }

        int w, h, channels;
        require(stbi_info_from_memory(data, int(size), &w, &h, &channels), "unsupported image");
        checkSize(w, h);
        std::unique_ptr<uint8_t, decltype(&stbi_image_free)> rgba(
            stbi_load_from_memory(data, int(size), &w, &h, &channels, 4), stbi_image_free);
        require(bool(rgba), "bad PNG/JPEG");
        Canvas canvas(w, h, 1, opt);
        canvas.add(rgba.get(), w, h, 0);
        return canvas;
    }

    void appendBlocks(Texture& out, const Bytes& src, int w, int h) {
        int pw = (w + 3) & ~3, ph = (h + 3) & ~3;
        int blocks = pw / 4;
        bool alpha = out.format == Format::ETC2_RGBA;
        // etcpak expects BGRA. Repeat edge pixels for partial blocks, including 2x2 and 1x1 mips.
        std::vector<uint32_t> bgra(pw * 4);
        std::vector<uint64_t> dst(blocks * (alpha ? 2 : 1));
        for (int y = 0; y < ph; y += 4) {
            for (int j = 0; j < 4; ++j) {
                auto row = src.data() + std::min(y + j, h - 1) * w * 4;
                for (int x = 0; x < pw; ++x) {
                    auto p = row + std::min(x, w - 1) * 4;
                    bgra[j * pw + x] = p[2] | p[1] << 8 | p[0] << 16 | uint32_t(p[3]) << 24;
                }
            }
            if (alpha) CompressEtc2Rgba(bgra.data(), dst.data(), blocks, pw, true);
            else CompressEtc1Rgb(bgra.data(), dst.data(), blocks, pw);
            auto bytes = reinterpret_cast<const uint8_t*>(dst.data());
            out.bytes.insert(out.bytes.end(), bytes, bytes + dst.size() * 8);
        }
    }
}

Texture Decode(std::span<const uint8_t> bytes, Options options) {
    require(!bytes.empty() && bytes.size() <= 32 * 1024 * 1024, "invalid input size");
    require(options.width > 0 && options.height > 0 &&
            options.width <= 4096 && options.height <= 4096, "invalid target size");
    auto canvas = decodeFrames(bytes, options);
    auto& out = canvas.result;
    auto& pixels = canvas.pixels;
    require(!out.frames.empty(), "no frames");
    if (options.compress) {
        out.format = Format::ETC1;
        for (size_t i = 3; i < pixels.size(); i += 4)
            if (pixels[i] != 255) { out.format = Format::ETC2_RGBA; break; }
    }
    int w = out.width, h = out.height;
    for (;;) {
        if (options.compress) appendBlocks(out, pixels, w, h);
        else out.bytes.insert(out.bytes.end(), pixels.begin(), pixels.end());
        if (!out.mipmaps || (w == 1 && h == 1)) break;
        int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        Bytes next(nw * nh * 4);
        resize(pixels.data(), w, h, next.data(), nw, nh, nw * 4);
        pixels = std::move(next);
        w = nw;
        h = nh;
    }
    return std::move(out);
}
}
