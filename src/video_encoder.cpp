#include "video_encoder.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Pre-include the project math.h in C++ mode: -Isrc makes FFmpeg's
// <math.h> resolve to this file, and #pragma once then suppresses that
// re-inclusion inside the extern "C" block below (where its C++
// overloads would be declared as C functions).
#include "math.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace cube {
namespace {

[[noreturn]] void throwAvError(int ret, const std::string& what) {
    char buffer[AV_ERROR_MAX_STRING_SIZE];
    av_strerror(ret, buffer, sizeof(buffer));
    throw std::runtime_error(what + ": " + buffer);
}

void checkRet(int ret, const std::string& what) {
    if (ret < 0) {
        throwAvError(ret, what);
    }
}

std::vector<std::string> candidatesFor(EncoderKind kind) {
    switch (kind) {
        case EncoderKind::Nvenc:
            return {"h264_nvenc"};
        case EncoderKind::X264:
            return {"libx264"};
        case EncoderKind::Auto:
        default:
            return {"h264_nvenc", "libx264"};
    }
}

}  // namespace

struct VideoEncoder::Impl {
    int width = 0;
    int height = 0;
    int fps = 0;
    std::string outputPath;
    std::string encoderName;
    std::int64_t nextPts = 0;
    bool closed = false;
    bool avioOpened = false;

    AVFormatContext* formatContext = nullptr;
    AVCodecContext* codecContext = nullptr;
    AVStream* stream = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* packet = nullptr;
    SwsContext* swsContext = nullptr;

    ~Impl() { freeAll(); }

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    void freeAll() noexcept {
        if (packet != nullptr) {
            av_packet_free(&packet);
            packet = nullptr;
        }
        if (frame != nullptr) {
            av_frame_free(&frame);
            frame = nullptr;
        }
        if (swsContext != nullptr) {
            sws_freeContext(swsContext);
            swsContext = nullptr;
        }
        if (codecContext != nullptr) {
            avcodec_free_context(&codecContext);
            codecContext = nullptr;
        }
        if (formatContext != nullptr) {
            if (avioOpened && formatContext->pb != nullptr) {
                avio_closep(&formatContext->pb);
            }
            avformat_free_context(formatContext);
            formatContext = nullptr;
        }
        stream = nullptr;
    }

    // Drain available packets from the encoder and write them to the file.
    // Returns true if receive_packet signalled EOF (flush finished).
    bool drainPackets() {
        while (true) {
            int ret = avcodec_receive_packet(codecContext, packet);
            if (ret == 0) {
                av_packet_rescale_ts(packet, codecContext->time_base,
                                     stream->time_base);
                if (packet->duration == 0) {
                    // libx264/h264_nvenc leave duration unset; without it
                    // the MP4 muxer under-reports the duration by one frame.
                    packet->duration = av_rescale_q(1, codecContext->time_base,
                                                    stream->time_base);
                }
                packet->stream_index = stream->index;
                checkRet(av_interleaved_write_frame(formatContext, packet),
                         "av_interleaved_write_frame failed");
                av_packet_unref(packet);
                continue;
            }
            if (ret == AVERROR(EAGAIN)) {
                return false;
            }
            if (ret == AVERROR_EOF) {
                return true;
            }
            throwAvError(ret, "avcodec_receive_packet failed");
        }
    }

    void sendFrame(AVFrame* input) {
        while (true) {
            int ret = avcodec_send_frame(codecContext, input);
            if (ret == 0) {
                return;
            }
            if (ret == AVERROR(EAGAIN)) {
                drainPackets();
                continue;
            }
            throwAvError(ret, "avcodec_send_frame failed");
        }
    }
};

VideoEncoder::VideoEncoder(const VideoEncoderOptions& options)
    : impl_(std::make_unique<Impl>()) {
    if (options.width <= 0 || options.height <= 0) {
        throw std::invalid_argument("VideoEncoder: width and height must be positive");
    }
    if (options.width % 2 != 0 || options.height % 2 != 0) {
        throw std::invalid_argument(
            "VideoEncoder: width and height must be even for yuv420p");
    }
    if (options.fps <= 0) {
        throw std::invalid_argument("VideoEncoder: fps must be positive");
    }
    if (options.outputPath.empty()) {
        throw std::invalid_argument("VideoEncoder: outputPath must not be empty");
    }

    impl_->width = options.width;
    impl_->height = options.height;
    impl_->fps = options.fps;
    impl_->outputPath = options.outputPath;

    checkRet(avformat_alloc_output_context2(&impl_->formatContext, nullptr,
                                            nullptr, options.outputPath.c_str()),
             "avformat_alloc_output_context2 failed");

    impl_->stream = avformat_new_stream(impl_->formatContext, nullptr);
    if (impl_->stream == nullptr) {
        throw std::runtime_error("VideoEncoder: avformat_new_stream failed");
    }
    impl_->stream->time_base = AVRational{1, options.fps};

    const std::vector<std::string> candidates = candidatesFor(options.encoder);
    std::string lastError;
    bool opened = false;

    for (const std::string& name : candidates) {
        const AVCodec* codec = avcodec_find_encoder_by_name(name.c_str());
        if (codec == nullptr) {
            lastError = "encoder '" + name + "' not found";
            continue;
        }

        impl_->codecContext = avcodec_alloc_context3(codec);
        if (impl_->codecContext == nullptr) {
            throw std::runtime_error("VideoEncoder: avcodec_alloc_context3 failed");
        }
        impl_->codecContext->codec_type = AVMEDIA_TYPE_VIDEO;
        impl_->codecContext->codec_id = codec->id;
        impl_->codecContext->width = options.width;
        impl_->codecContext->height = options.height;
        impl_->codecContext->time_base = AVRational{1, options.fps};
        impl_->codecContext->framerate = AVRational{options.fps, 1};
        impl_->codecContext->pix_fmt = AV_PIX_FMT_YUV420P;
        impl_->codecContext->gop_size = 30;
        impl_->codecContext->thread_count = 0;

        if (name == "h264_nvenc") {
            checkRet(av_opt_set(impl_->codecContext->priv_data, "preset", "p4",
                                AV_OPT_SEARCH_CHILDREN),
                     "setting nvenc preset failed");
        } else if (name == "libx264") {
            checkRet(av_opt_set(impl_->codecContext->priv_data, "preset", "veryfast",
                                AV_OPT_SEARCH_CHILDREN),
                     "setting libx264 preset failed");
        }

        int ret = avcodec_open2(impl_->codecContext, codec, nullptr);
        if (ret < 0) {
            char buffer[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, buffer, sizeof(buffer));
            lastError = "avcodec_open2 for '" + name + "' failed: " + buffer;
            avcodec_free_context(&impl_->codecContext);
            continue;
        }

        impl_->encoderName = name;
        opened = true;
        break;
    }

    if (!opened) {
        throw std::runtime_error("VideoEncoder: no usable H.264 encoder (" +
                                 lastError + ")");
    }

    checkRet(avcodec_parameters_from_context(impl_->stream->codecpar,
                                             impl_->codecContext),
             "avcodec_parameters_from_context failed");
    impl_->stream->codecpar->codec_tag = 0;

    if (!(impl_->formatContext->oformat->flags & AVFMT_NOFILE)) {
        checkRet(avio_open(&impl_->formatContext->pb, options.outputPath.c_str(),
                           AVIO_FLAG_WRITE),
                 "avio_open failed");
        impl_->avioOpened = true;
    }

    checkRet(avformat_write_header(impl_->formatContext, nullptr),
             "avformat_write_header failed");

    impl_->swsContext = sws_getContext(
        options.width, options.height, AV_PIX_FMT_RGBA, options.width,
        options.height, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr,
        nullptr);
    if (impl_->swsContext == nullptr) {
        throw std::runtime_error("VideoEncoder: sws_getContext failed");
    }

    impl_->frame = av_frame_alloc();
    if (impl_->frame == nullptr) {
        throw std::runtime_error("VideoEncoder: av_frame_alloc failed");
    }
    impl_->frame->format = AV_PIX_FMT_YUV420P;
    impl_->frame->width = options.width;
    impl_->frame->height = options.height;
    checkRet(av_frame_get_buffer(impl_->frame, 0),
             "av_frame_get_buffer failed");

    impl_->packet = av_packet_alloc();
    if (impl_->packet == nullptr) {
        throw std::runtime_error("VideoEncoder: av_packet_alloc failed");
    }

    std::cerr << "VideoEncoder: using " << impl_->encoderName << " for "
              << options.outputPath << " (" << options.width << 'x'
              << options.height << " @ " << options.fps << " fps)\n";
}

VideoEncoder::~VideoEncoder() {
    try {
        close();
    } catch (...) {
        // Destructor must not throw; Impl's destructor frees remaining handles.
    }
}

void VideoEncoder::encodeFrame(const std::uint8_t* rgba, std::size_t byteCount) {
    if (impl_ == nullptr || impl_->closed) {
        throw std::runtime_error("VideoEncoder: encodeFrame called after close()");
    }
    if (rgba == nullptr) {
        throw std::invalid_argument("VideoEncoder: rgba pointer must not be null");
    }
    const std::size_t expected =
        static_cast<std::size_t>(impl_->width) *
        static_cast<std::size_t>(impl_->height) * 4U;
    if (byteCount != expected) {
        throw std::invalid_argument("VideoEncoder: byteCount does not match "
                                    "width*height*4");
    }

    impl_->frame->pts = impl_->nextPts++;
    const std::uint8_t* srcData[1] = {rgba};
    const int srcStride[1] = {impl_->width * 4};
    sws_scale(impl_->swsContext, srcData, srcStride, 0, impl_->height,
              impl_->frame->data, impl_->frame->linesize);

    impl_->sendFrame(impl_->frame);
    impl_->drainPackets();
}

void VideoEncoder::close() {
    if (impl_ == nullptr || impl_->closed) {
        return;
    }
    // Mark closed first so a failing flush cannot be retried into a worse
    // state; Impl's destructor still frees any handles left behind.
    impl_->closed = true;

    try {
        impl_->sendFrame(nullptr);  // Flush the encoder.
        impl_->drainPackets();      // Drain until AVERROR_EOF.
        checkRet(av_write_trailer(impl_->formatContext),
                 "av_write_trailer failed");
    } catch (...) {
        impl_->freeAll();
        throw;
    }
    impl_->freeAll();
}

}  // namespace cube
