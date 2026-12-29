#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace cube {

enum class EncoderKind { Auto, Nvenc, X264 };

struct VideoEncoderOptions {
    std::string outputPath = "cube.mp4";
    int width = 1280;
    int height = 720;
    int fps = 30;
    EncoderKind encoder = EncoderKind::Auto;
};

class VideoEncoder {
  public:
    explicit VideoEncoder(const VideoEncoderOptions&);  // opens file, picks codec
    ~VideoEncoder();                                    // flushes if not closed

    void encodeFrame(const std::uint8_t* rgba, std::size_t byteCount);
    void close();  // idempotent, flushes

  private:
    // All AV* handles are owned exclusively by video_encoder.cpp via Impl.
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cube
