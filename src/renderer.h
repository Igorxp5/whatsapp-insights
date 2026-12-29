#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "cube.h"
#include "math.h"

namespace cube {

struct DeviceInfo {
    std::size_t index;
    std::uint32_t vendorId;
    std::uint32_t deviceType;
    std::string name;
};

struct RendererOptions {
    int width = 1280;
    int height = 720;
    std::string device;  // "" = default heuristic
    bool preview = false;
    bool validation = false;
};

class Renderer {
  public:
    Renderer(const RendererOptions&, const Mesh&);
    ~Renderer();

    // Returns RGBA8, row-major, top-left origin, width*height*4 bytes.
    std::vector<std::uint8_t> renderFrame(const Mat4& model, const Mat4& view, const Mat4& proj);

    static std::vector<DeviceInfo> listDevices(bool validation = false);

  private:
    // All Vk* handles are owned exclusively by renderer.cpp via Impl.
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cube
