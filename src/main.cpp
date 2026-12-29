#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "cube.h"
#include "math.h"
#include "renderer.h"
#include "video_encoder.h"

namespace {

struct Config {
    std::string output = "cube.mp4";
    int width = 1280;
    int height = 720;
    int fps = 30;
    double duration = 10.0;
    cube::EncoderKind encoder = cube::EncoderKind::Auto;
    bool preview = false;
    bool validation = false;
    std::string device;  // "" = default heuristic
    bool listDevices = false;
};

void printUsage(std::ostream& out) {
    out << "Usage: cube_video [options]\n"
           "\n"
           "Options:\n"
           "  --output <file>          Output MP4 file (default: cube.mp4)\n"
           "  --width <pixels>         Frame width (default: 1280)\n"
           "  --height <pixels>        Frame height (default: 720)\n"
           "  --fps <rate>             Frames per second (default: 30)\n"
           "  --duration <seconds>     Video duration (default: 10)\n"
           "  --encoder auto|nvenc|x264\n"
           "                           Encoder selection (default: auto)\n"
           "  --preview                Show a live window\n"
           "  --validation             Enable Vulkan validation layers\n"
           "  --device <index|name>    GPU to render on (default: first discrete NVIDIA)\n"
           "  --list-devices           List enumerated devices and exit\n"
           "  --help                   Show this help and exit\n";
}

std::string toLower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool parseIntegerStrict(const std::string& text, long long& out) {
    if (text.empty()) {
        return false;
    }
    long long value = 0;
    const char* first = text.data();
    const char* last = first + text.size();
    const std::from_chars_result result = std::from_chars(first, last, value);
    if (result.ec != std::errc() || result.ptr != last) {
        return false;
    }
    out = value;
    return true;
}

bool parseDoubleStrict(const std::string& text, double& out) {
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(value)) {
        return false;
    }
    out = value;
    return true;
}

bool parseEncoder(const std::string& text, cube::EncoderKind& out) {
    const std::string lowered = toLower(text);
    if (lowered == "auto") {
        out = cube::EncoderKind::Auto;
        return true;
    }
    if (lowered == "nvenc") {
        out = cube::EncoderKind::Nvenc;
        return true;
    }
    if (lowered == "x264") {
        out = cube::EncoderKind::X264;
        return true;
    }
    return false;
}

// Returns false on a bad argument, after printing the error and usage to
// stderr. helpRequested is set (and true returned) for --help/-h.
bool parseArgs(int argc, char* argv[], Config& config, bool& helpRequested) {
    helpRequested = false;
    auto fail = [](const std::string& message) {
        std::cerr << "Error: " << message << '\n';
        printUsage(std::cerr);
        return false;
    };

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(std::cout);
            helpRequested = true;
            return true;
        }
        if (arg == "--preview") {
            config.preview = true;
            continue;
        }
        if (arg == "--validation") {
            config.validation = true;
            continue;
        }
        if (arg == "--list-devices") {
            config.listDevices = true;
            continue;
        }

        // Value options, in either "--name value" or "--name=value" form.
        std::string name = arg;
        std::string value;
        bool hasInlineValue = false;
        const std::size_t eq = arg.find('=');
        if (eq != std::string::npos && arg.rfind("--", 0) == 0) {
            name = arg.substr(0, eq);
            value = arg.substr(eq + 1);
            hasInlineValue = true;
        }

        if (name != "--output" && name != "--width" && name != "--height" &&
            name != "--fps" && name != "--duration" && name != "--encoder" &&
            name != "--device") {
            return fail("unknown argument: " + arg);
        }
        if (!hasInlineValue) {
            if (i + 1 >= argc) {
                return fail("missing value for " + name);
            }
            value = argv[++i];
        }
        if (value.empty()) {
            return fail("empty value for " + name);
        }

        if (name == "--output") {
            config.output = value;
        } else if (name == "--device") {
            config.device = value;
        } else if (name == "--encoder") {
            if (!parseEncoder(value, config.encoder)) {
                return fail("invalid --encoder value '" + value +
                            "' (expected auto, nvenc, or x264)");
            }
        } else if (name == "--duration") {
            if (!parseDoubleStrict(value, config.duration)) {
                return fail("invalid --duration value '" + value + "'");
            }
        } else {
            long long parsed = 0;
            if (!parseIntegerStrict(value, parsed)) {
                return fail("invalid " + name + " value '" + value + "'");
            }
            if (name == "--width") {
                if (parsed < 1 || parsed > 100000) {
                    return fail("--width must be a positive integer");
                }
                config.width = static_cast<int>(parsed);
            } else if (name == "--height") {
                if (parsed < 1 || parsed > 100000) {
                    return fail("--height must be a positive integer");
                }
                config.height = static_cast<int>(parsed);
            } else {  // --fps
                if (parsed < 1 || parsed > 100000) {
                    return fail("--fps must be a positive integer");
                }
                config.fps = static_cast<int>(parsed);
            }
        }
    }

    // Semantic validation: yuv420p requires even dimensions, and the
    // duration must yield at least one frame.
    if (config.output.empty()) {
        return fail("--output must not be empty");
    }
    if (config.width % 2 != 0 || config.height % 2 != 0) {
        return fail("--width and --height must be even (yuv420p encoding)");
    }
    if (!std::isfinite(config.duration) || config.duration <= 0.0) {
        return fail("--duration must be a positive number of seconds");
    }
    const double frameCount = config.duration * static_cast<double>(config.fps);
    if (!std::isfinite(frameCount) || frameCount < 0.5 ||
        frameCount > 9007199254740992.0) {
        return fail("--duration and --fps would produce an invalid frame count");
    }
    return true;
}

int printDeviceList(const Config& config) {
    const std::vector<cube::DeviceInfo> devices = cube::Renderer::listDevices(config.validation);
    std::cout << "Available devices:\n";
    if (devices.empty()) {
        std::cout << "  (none enumerated)\n";
        return 0;
    }
    for (const cube::DeviceInfo& device : devices) {
        std::cout << "  [" << device.index << "] vendor=0x" << std::hex << std::setw(4)
                  << std::setfill('0') << device.vendorId << std::dec << " type="
                  << device.deviceType << " name=\"" << device.name << "\"\n";
    }
    return 0;
}

void runRender(const Config& config) {
    const long long totalFrames = std::llround(config.duration * static_cast<double>(config.fps));

    const cube::Mesh mesh = cube::buildCubeMesh();

    cube::RendererOptions rendererOptions;
    rendererOptions.width = config.width;
    rendererOptions.height = config.height;
    rendererOptions.device = config.device;
    rendererOptions.preview = config.preview;
    rendererOptions.validation = config.validation;
    cube::Renderer renderer(rendererOptions, mesh);

    cube::VideoEncoderOptions encoderOptions;
    encoderOptions.outputPath = config.output;
    encoderOptions.width = config.width;
    encoderOptions.height = config.height;
    encoderOptions.fps = config.fps;
    encoderOptions.encoder = config.encoder;
    cube::VideoEncoder encoder(encoderOptions);

    const cube::Mat4 view = cube::lookAt(cube::Vec3{3.2f, 2.2f, 3.2f}, cube::Vec3{0.0f, 0.0f, 0.0f},
                                         cube::Vec3{0.0f, 1.0f, 0.0f});
    constexpr float kFovYRadians = 45.0f * 3.14159265358979323846f / 180.0f;
    const cube::Mat4 proj = cube::perspective(
        kFovYRadians, static_cast<float>(config.width) / static_cast<float>(config.height),
        0.1f, 100.0f);

    std::cerr << "Rendering " << totalFrames << " frames (" << config.width << 'x'
              << config.height << " @ " << config.fps << " fps) to " << config.output << '\n';

    bool closed = false;
    try {
        for (long long frame = 0; frame < totalFrames; ++frame) {
            const double t = static_cast<double>(frame) / static_cast<double>(config.fps);
            const float yaw = static_cast<float>(2.0 * 3.14159265358979323846 * t / 5.0);
            const float tilt = static_cast<float>(
                0.35 * std::sin(2.0 * 3.14159265358979323846 * t / 10.0));
            const cube::Mat4 model = cube::multiply(cube::rotationY(yaw), cube::rotationX(tilt));

            const std::vector<std::uint8_t> pixels = renderer.renderFrame(model, view, proj);
            encoder.encodeFrame(pixels.data(), pixels.size());

            if (frame % 30 == 0 || frame + 1 == totalFrames) {
                std::cerr << "Frame " << (frame + 1) << " / " << totalFrames << '\n';
            }
        }
        encoder.close();
        closed = true;
    } catch (...) {
        if (!closed) {
            try {
                encoder.close();
            } catch (...) {
                // Preserve the original error; the destructor flushes too.
            }
        }
        throw;
    }

    std::cerr << "Done: wrote " << totalFrames << " frames to " << config.output << '\n';
}

}  // namespace

int main(int argc, char* argv[]) {
    Config config;
    bool helpRequested = false;
    if (!parseArgs(argc, argv, config, helpRequested)) {
        return 2;
    }
    if (helpRequested) {
        return 0;
    }

    try {
        if (config.listDevices) {
            return printDeviceList(config);
        }
        runRender(config);
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Error: unknown failure\n";
        return 1;
    }
    return 0;
}
