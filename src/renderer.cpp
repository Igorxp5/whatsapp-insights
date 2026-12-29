#include "renderer.h"

namespace cube {

// T0 stub: no Vulkan/SDL work yet. T3 implements the real renderer;
// all Vk* handles will live in Impl here, not in the frozen header.

struct Renderer::Impl {
    int width = 0;
    int height = 0;
};

Renderer::Renderer(const RendererOptions& options, const Mesh& /*mesh*/)
    : impl_(std::make_unique<Impl>()) {
    impl_->width = options.width;
    impl_->height = options.height;
}

Renderer::~Renderer() = default;

std::vector<std::uint8_t> Renderer::renderFrame(const Mat4& /*model*/, const Mat4& /*view*/,
                                                const Mat4& /*proj*/) {
    // No-op: return a correctly sized, all-black RGBA buffer.
    const std::size_t pixelCount =
        static_cast<std::size_t>(impl_->width > 0 ? impl_->width : 0) *
        static_cast<std::size_t>(impl_->height > 0 ? impl_->height : 0);
    return std::vector<std::uint8_t>(pixelCount * 4, 0);
}

std::vector<DeviceInfo> Renderer::listDevices(bool /*validation*/) {
    // No-op: no devices enumerated yet.
    return {};
}

}  // namespace cube
