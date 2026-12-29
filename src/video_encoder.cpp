#include "video_encoder.h"

namespace cube {

// T0 stub: no FFmpeg work yet. T4 implements the real encoder;
// all AV* handles will live in Impl here, not in the frozen header.

struct VideoEncoder::Impl {
    bool closed = false;
};

VideoEncoder::VideoEncoder(const VideoEncoderOptions& /*options*/)
    : impl_(std::make_unique<Impl>()) {}

VideoEncoder::~VideoEncoder() { close(); }

void VideoEncoder::encodeFrame(const std::uint8_t* /*rgba*/, std::size_t /*byteCount*/) {
    // No-op.
}

void VideoEncoder::close() {
    // Idempotent.
    if (impl_) {
        impl_->closed = true;
    }
}

}  // namespace cube
