#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "../src/video_encoder.h"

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

std::vector<std::uint8_t> gradientFrame(int width, int height, int frameIndex) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) *
                                   static_cast<std::size_t>(height) * 4U);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                 static_cast<std::size_t>(x)) *
                4U;
            rgba[offset + 0] =
                static_cast<std::uint8_t>(x * 255 / (width - 1));
            rgba[offset + 1] =
                static_cast<std::uint8_t>(y * 255 / (height - 1));
            rgba[offset + 2] = static_cast<std::uint8_t>(
                (x + y + frameIndex * 8) & 0xFF);
            rgba[offset + 3] = 255;
        }
    }
    return rgba;
}

bool isNonEmptyFile(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) &&
           std::filesystem::file_size(path, ec) > 0;
}

void encodeGradientVideo(const cube::VideoEncoderOptions& options, int frameCount) {
    cube::VideoEncoder encoder(options);
    for (int i = 0; i < frameCount; ++i) {
        const std::vector<std::uint8_t> frame =
            gradientFrame(options.width, options.height, i);
        encoder.encodeFrame(frame.data(), frame.size());
    }
    encoder.close();
}

}  // namespace

int main() {
    constexpr int kWidth = 320;
    constexpr int kHeight = 240;
    constexpr int kFps = 30;
    constexpr int kFrameCount = 30;

    // Auto selection (h264_nvenc preferred, libx264 fallback). The
    // implementation logs the encoder actually used; the produced file
    // can be checked with ffprobe.
    {
        cube::VideoEncoderOptions options;
        options.outputPath = "encoder_test.mp4";
        options.width = kWidth;
        options.height = kHeight;
        options.fps = kFps;
        options.encoder = cube::EncoderKind::Auto;
        std::error_code ec;
        std::filesystem::remove(options.outputPath, ec);
        encodeGradientVideo(options, kFrameCount);
        CHECK(isNonEmptyFile(options.outputPath));
        std::cout << "encoder_test: Auto -> " << options.outputPath << " ("
                  << std::filesystem::file_size(options.outputPath, ec)
                  << " bytes)\n";
    }

    // Explicit libx264 path.
    {
        cube::VideoEncoderOptions options;
        options.outputPath = "encoder_test_x264.mp4";
        options.width = kWidth;
        options.height = kHeight;
        options.fps = kFps;
        options.encoder = cube::EncoderKind::X264;
        std::error_code ec;
        std::filesystem::remove(options.outputPath, ec);
        encodeGradientVideo(options, kFrameCount);
        CHECK(isNonEmptyFile(options.outputPath));
        std::cout << "encoder_test: X264 -> " << options.outputPath << " ("
                  << std::filesystem::file_size(options.outputPath, ec)
                  << " bytes)\n";
    }

    // Destructor flushes when close() was not called.
    {
        cube::VideoEncoderOptions options;
        options.outputPath = "encoder_test_dtor.mp4";
        options.width = kWidth;
        options.height = kHeight;
        options.fps = kFps;
        options.encoder = cube::EncoderKind::X264;
        std::error_code ec;
        std::filesystem::remove(options.outputPath, ec);
        {
            cube::VideoEncoder encoder(options);
            for (int i = 0; i < 5; ++i) {
                const std::vector<std::uint8_t> frame =
                    gradientFrame(kWidth, kHeight, i);
                encoder.encodeFrame(frame.data(), frame.size());
            }
        }
        CHECK(isNonEmptyFile(options.outputPath));
    }

    // Bad input and use-after-close are rejected.
    {
        cube::VideoEncoderOptions options;
        options.outputPath = "encoder_test_errors.mp4";
        options.width = kWidth;
        options.height = kHeight;
        options.fps = kFps;
        options.encoder = cube::EncoderKind::X264;
        std::error_code ec;
        std::filesystem::remove(options.outputPath, ec);
        cube::VideoEncoder encoder(options);
        const std::vector<std::uint8_t> frame =
            gradientFrame(kWidth, kHeight, 0);
        bool threw = false;
        try {
            encoder.encodeFrame(frame.data(), frame.size() - 1);
        } catch (const std::exception&) {
            threw = true;
        }
        CHECK(threw);
        encoder.encodeFrame(frame.data(), frame.size());
        encoder.close();
        encoder.close();  // Idempotent.
        threw = false;
        try {
            encoder.encodeFrame(frame.data(), frame.size());
        } catch (const std::exception&) {
            threw = true;
        }
        CHECK(threw);
        CHECK(isNonEmptyFile(options.outputPath));
    }

    if (failures != 0) {
        std::cerr << failures << " encoder_test check(s) failed\n";
        return 1;
    }
    std::cout << "encoder_test: all checks passed\n";
    return 0;
}
