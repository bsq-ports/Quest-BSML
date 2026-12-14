#include "Pipeline.hpp"
#include "Worker.hpp"
#include <algorithm>
#include <iostream>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

using namespace BSML::Images;

void check(bool condition, const char* name) {
    if (!condition) throw std::runtime_error(name);
}

int main(int argc, char** argv) try {
    if (argc != 2) return 2;
    Worker worker;
    const Options cover{256, 256, true, true, true, true};
    auto loadCover = [&](std::string file) {
        return worker.submitFile(std::string(argv[1]) + "/" + file, cover).get();
    };
    for (auto file : {"missing.jpg", "bad.png"}) {
        try { loadCover(file); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("accepted unreadable cover");
    }
    for (auto file : {"anim.gif", "anim.webp", "color.avif", "large.jpg", "large.png"}) {
        auto result = loadCover(file);
        check(result.frames.size() == 1 && result.mipmaps, "song cover must be a single texture");
        bool large = std::string(file).starts_with("large");
        check(result.width == (large ? 256 : 64) && result.height == result.width / 2, "song cover dimensions");
        if (large) check(result.bytes.size() == (result.format == Format::ETC1 ? 21864 : 43728), "cover mip payload");
    }
    auto save = [&](std::string name, const Texture& result) {
        std::ofstream file(std::string(argv[1]) + "/" + name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(result.bytes.data()), result.bytes.size());
        check(file.good(), "failed to write texture");
    };
    auto load = [&](std::string name, Options opt) {
        std::ifstream f(std::string(argv[1]) + "/" + name, std::ios::binary);
        check(f.good(), "missing fixture");
        std::vector<uint8_t> data(std::istreambuf_iterator<char>(f), {});
        auto job = worker.submit(data, opt);
        check(job.valid(), "submission failed");
        std::fill(data.begin(), data.end(), 0);
        return job.get();
    };
    for (auto file : {"color.png", "color.jpg", "color.webp", "color.avif", "color.gif"}) {
        std::cout << file << std::endl;
        auto raw = load(file, {16, 16, true, false, false});
        check(raw.width == 16 && raw.height == 8 && raw.bytes.size() == 512, "aspect");
        check(raw.bytes[2] > 220 && raw.bytes[0] < 30 && raw.bytes[448] > 220, "orientation or channel order");
        auto etc = load(file, {16, 16});
        save(std::string(file) + ".etc1", etc);
        check(etc.format == Format::ETC1 && etc.bytes.size() == (8 + 2 + 1 + 1 + 1) * 8, "ETC1 mip chain");
        check(etc.bytes[2] > etc.bytes[0] && etc.bytes[32] > etc.bytes[34], "ETC1 channel order");
    }
    auto alpha = load("alpha.png", {9, 7, false});
    save("alpha.etc2", alpha);
    check(alpha.width == 9 && alpha.height == 7 && alpha.format == Format::ETC2_RGBA, "alpha detection");
    check(alpha.bytes.size() == (6 + 1 + 1 + 1) * 16, "ETC2 NPOT mip chain");
    check(alpha.bytes[0] >= 120 && alpha.bytes[0] <= 135 && alpha.bytes[8] > alpha.bytes[10], "ETC2 alpha or color");
    auto tiny = load("alpha.png", {4096, 4096, true, false, false});
    check(tiny.width == 64 && tiny.height == 32 && tiny.bytes.size() == 8192, "no upscale");
    for (auto file : {"large.jpg", "large.png"}) {
        auto result = load(file, {512, 512});
        check(result.width == 512 && result.height == 256 && result.mipmaps, "large image size");
        bool opaque = std::string(file) == "large.jpg";
        check(result.format == (opaque ? Format::ETC1 : Format::ETC2_RGBA), "large image format");
        check(result.bytes.size() == (opaque ? 87400 : 174800), "large image mip payload");
        std::cout << file << " 512x256 including mips: " << result.bytes.size() << " bytes\n";
    }
    for (auto file : {"anim.gif", "anim.webp"}) {
        auto a = load(file, {15, 11, false, false, true});
        check(!a.mipmaps && a.frames.size() == 2, "atlas");
        auto first = a.frames[0], second = a.frames[1];
        check(first.delayMs == 80 && second.delayMs == 120, "timing");
        check(a.bytes[(first.y * a.width + first.x) * 4] == 255 &&
              a.bytes[(second.y * a.width + second.x) * 4 + 1] == 255, "atlas pixels");
        auto packed = load(file, {15, 11, false});
        save(std::string(file) + ".etc1", packed);
        check(packed.frames.size() == 2 && packed.bytes.size() == a.bytes.size() / 8, "compressed atlas");
    }
    for (auto file : {"bad.png", "bad.webp", "bad.avif", "bad.gif", "bad.jpg"}) {
        try { load(file, {10, 10}); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("accepted bad input");
    }
    check(!worker.submit({}, {64, 64}).valid(), "empty request");
    try { load("color.png", {0, 10}); }
    catch (const std::runtime_error&) { std::cout << "All image checks passed\n"; return 0; }
    throw std::runtime_error("accepted invalid dimensions");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
