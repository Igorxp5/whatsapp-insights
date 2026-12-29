#include <iostream>

// T0 stub: print usage and exit 0. T5 implements the CLI and frame loop.
int main() {
    std::cout << "Usage: cube_video [options]\n"
              << "\n"
              << "Options:\n"
              << "  --output <file>          Output MP4 file (default: cube.mp4)\n"
              << "  --width <pixels>         Frame width (default: 1280)\n"
              << "  --height <pixels>        Frame height (default: 720)\n"
              << "  --fps <rate>             Frames per second (default: 30)\n"
              << "  --duration <seconds>     Video duration (default: 10)\n"
              << "  --encoder auto|nvenc|x264\n"
              << "                           Encoder selection (default: auto)\n"
              << "  --preview                Show a live window\n"
              << "  --validation             Enable Vulkan validation layers\n"
              << "  --device <index|name>    GPU to render on (default: first discrete NVIDIA)\n"
              << "  --list-devices           List enumerated devices and exit\n";
    return 0;
}
