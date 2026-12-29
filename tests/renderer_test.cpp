#include <cmath>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "../src/renderer.h"

namespace {

int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << ": "     \
                      << #condition << '\n';                                 \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

// Locally generated fixture: a single red quad in the z=0 plane, built as
// triangle soup (no indices). Deliberately independent of cube.cpp.
cube::Mesh makeFixtureQuad() {
    cube::Mesh mesh;
    const std::array<float, 3> normal{0.0f, 0.0f, 1.0f};
    const std::array<float, 3> red{1.0f, 0.0f, 0.0f};
    auto vert = [&normal, &red](float x, float y) {
        cube::Vertex v;
        v.position = {x, y, 0.0f};
        v.normal = normal;
        v.color = red;
        return v;
    };
    // Two counter-clockwise triangles when viewed from +Z.
    mesh.vertices = {vert(-0.5f, -0.5f), vert(0.5f, -0.5f), vert(0.5f, 0.5f),
                     vert(-0.5f, -0.5f), vert(0.5f, 0.5f), vert(-0.5f, 0.5f)};
    return mesh;
}

}  // namespace

int main() {
    // listDevices() enumerates at least one device, in order.
    const std::vector<cube::DeviceInfo> devices = cube::Renderer::listDevices();
    CHECK(!devices.empty());
    for (std::size_t i = 0; i < devices.size(); ++i) {
        CHECK(devices[i].index == i);
        CHECK(!devices[i].name.empty());
        std::cout << "device [" << devices[i].index << "] vendor=0x" << std::hex
                  << devices[i].vendorId << std::dec << " type=" << devices[i].deviceType
                  << " name=\"" << devices[i].name << "\"\n";
    }
    if (devices.empty()) {
        std::cerr << "renderer_test: no devices enumerated\n";
        return 1;
    }

    // Default (discrete NVIDIA, or fallback) headless render of the fixture.
    constexpr int kWidth = 64;
    constexpr int kHeight = 48;
    cube::RendererOptions options;
    options.width = kWidth;
    options.height = kHeight;
    // device left empty: default heuristic; preview left false: surface-free.

    std::vector<std::uint8_t> pixels;
    try {
        cube::Renderer renderer(options, makeFixtureQuad());
        const cube::Mat4 model = cube::identity();
        const cube::Mat4 view = cube::lookAt(cube::Vec3{0.0f, 0.0f, 3.0f},
                                             cube::Vec3{0.0f, 0.0f, 0.0f},
                                             cube::Vec3{0.0f, 1.0f, 0.0f});
        const cube::Mat4 proj = cube::perspective(3.141592653589793f / 4.0f,
                                                  static_cast<float>(kWidth) /
                                                      static_cast<float>(kHeight),
                                                  0.1f, 10.0f);
        pixels = renderer.renderFrame(model, view, proj);

        CHECK(pixels.size() == static_cast<std::size_t>(kWidth) *
                                   static_cast<std::size_t>(kHeight) * 4u);

        // The quad must appear: non-black, red-dominant pixels, including the
        // centre of the frame.
        std::size_t nonBlack = 0;
        std::size_t redDominant = 0;
        for (std::size_t p = 0; p + 3 < pixels.size(); p += 4) {
            if (pixels[p] > 0 || pixels[p + 1] > 0 || pixels[p + 2] > 0) {
                ++nonBlack;
            }
            if (pixels[p] > 10 && pixels[p] > pixels[p + 1] + 10 &&
                pixels[p] > pixels[p + 2] + 10) {
                ++redDominant;
            }
        }
        CHECK(nonBlack > 0);
        CHECK(redDominant > 0);
        const std::size_t centre = (static_cast<std::size_t>(kHeight / 2) *
                                        static_cast<std::size_t>(kWidth) +
                                    static_cast<std::size_t>(kWidth / 2)) *
                                   4;
        CHECK(centre + 3 < pixels.size());
        if (centre + 3 < pixels.size()) {
            CHECK(pixels[centre] > 10);
            CHECK(pixels[centre] > pixels[centre + 1] + 10);
            CHECK(pixels[centre] > pixels[centre + 2] + 10);
        }

        // Deterministic: a second identical frame must match byte-for-byte.
        const std::vector<std::uint8_t> again = renderer.renderFrame(model, view, proj);
        CHECK(again == pixels);
    } catch (const std::exception& error) {
        std::cerr << "FAIL: default render threw: " << error.what() << '\n';
        ++failures;
    }

    // A bogus selector must throw, and the error must carry the device list.
    cube::RendererOptions bogusOptions = options;
    bogusOptions.device = "bogus-no-such-device-xyz";
    bool threw = false;
    std::string what;
    try {
        cube::Renderer bogus(bogusOptions, makeFixtureQuad());
    } catch (const std::exception& error) {
        threw = true;
        what = error.what();
    }
    CHECK(threw);
    if (threw) {
        CHECK(what.find("Available devices:") != std::string::npos);
        CHECK(what.find(devices.front().name) != std::string::npos);
    }

    if (failures != 0) {
        std::cerr << failures << " renderer_test check(s) failed\n";
        return 1;
    }
    std::cout << "renderer_test: listDevices + default headless fixture render "
                 "(non-black, deterministic) + bogus selector -- all checks passed\n";
    return 0;
}
