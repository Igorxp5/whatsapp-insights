# 3×3 Rubik's Cube Video Renderer

A small C++20 program that renders a rotating 3×3 Rubik's cube on the
selected GPU (the NVIDIA RTX 3050 Laptop GPU by default) using **SDL3 +
Vulkan**, captures every frame off-screen, and encodes a **10-second MP4
video** using the **FFmpeg development libraries**, not the `ffmpeg` CLI.

Default output: `cube.mp4`, 1280×720, 30 fps, 300 frames, H.264.

The cube is generated on the CPU as 26 cubies (the invisible centre core
is skipped), each with a black plastic box, plus 54 inset coloured
stickers (9 per face). The standard colour scheme is used: white top,
yellow bottom, red front, orange back, green right, blue left. Shading
is simple Lambert lighting from a fixed light direction; there are no
textures.

Animation is whole-cube rotation only. The cube spins about Y (one
revolution every 5 s) with a gentle oscillating X tilt, and the camera
is fixed at a 3/4 angle. Face-turn / scramble animation is out of scope
for v1. There is no audio track.

## Prerequisites

All of the following are already installed on this machine:

- Fedora 44, NVIDIA GeForce RTX 3050 Laptop GPU (4 GiB VRAM, CUDA 8.6,
  driver 620.85.02)
- Vulkan headers and loader 1.4.341
- SDL3 3.4.22
- `glslc` (glslc-2026.1) and `glslangValidator` for shader compilation
- FFmpeg development libraries 8.1.4 (`libavcodec`, `libavformat`,
  `libavutil`, `libswscale`)
- CMake and g++

No GLM is used; a small hand-rolled `math.h` provides the vector and
matrix helpers instead.

## Build and run

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/cube_video                       # -> ./cube.mp4 (10 s, 1280x720, 30 fps)
./build/cube_video --preview             # also show a live window
./build/cube_video --encoder x264 --width 1920 --height 1080
./build/cube_video --list-devices        # enumerate GPUs, then exit
./build/cube_video --device 1            # render on enumeration index 1
./build/cube_video --device "RTX 3050"   # render on first name match
ctest --test-dir build --output-on-failure
```

## CLI reference

| Option | Meaning |
|---|---|
| `--output <file>` | Output MP4 file. Default: `cube.mp4`. |
| `--width` | Frame width in pixels. Default: 1280. |
| `--height` | Frame height in pixels. Default: 720. |
| `--fps` | Frames per second. Default: 30. |
| `--duration` | Duration in seconds. Default: 10 (300 frames at 30 fps). |
| `--encoder auto\|nvenc\|x264` | Encoder to use: `auto` prefers `h264_nvenc` and falls back to `libx264`; `nvenc` selects `h264_nvenc`; `x264` selects `libx264`. |
| `--preview` | Additionally show a live window. The off-screen image is blitted to an SDL3 Vulkan swapchain for presentation; the default headless mode creates no surface or swapchain. |
| `--validation` | Enable Vulkan debug utils. Debug builds only. |
| `--device <index\|name-substring>` | GPU to render on. Default: first discrete NVIDIA device (see below). |
| `--list-devices` | Print the enumerated devices and exit, before creating a window or renderer. |

### `--device` and `--list-devices`

`--device` is resolved by enumerating devices with
`vkEnumeratePhysicalDevices`:

- No `--device`: pick the first `PHYSICAL_DEVICE_TYPE_DISCRETE_GPU`
  with vendor `0x10DE` (NVIDIA) that has a graphics queue family;
  fall back to the first device with a graphics queue.
- `--device <index>`: 0-based enumeration index. This is unambiguous
  and is the way to pick between the two identical RTX 3050 entries
  on this machine.
- `--device <name>`: case-insensitive substring of the device name
  (e.g. `"RTX 3050"`, `UHD`, `llvmpipe`). The first match wins; if
  more than one device matches, a warning naming the chosen device
  is printed.

The selected device must have a graphics queue family (and a present
queue family when `--preview` is used). On no match or a device
without a usable queue, the program fails fast and prints the
enumerated device list.

`--list-devices` prints the index, vendor, type, and name of every
enumerated device and exits.

On this machine, enumeration is: `0` = Intel UHD iGPU, `1` and `2` =
two identical NVIDIA RTX 3050 entries, `3` = llvmpipe (CPU).

`--device` only chooses the rendering GPU; encoding is unaffected.

## Host readback → NVENC encoding path

Frames do not go directly from the GPU to the encoder. Each frame is
rendered off-screen to a `VkImage` (colour + depth) instead of being
presented to the screen, then:

1. The image is copied to a host-visible buffer and the fence is
   waited on before the pixels are touched.
2. The frame is returned to the caller as host RGBA pixels.
3. `libswscale` converts the RGBA frame to a `yuv420p` `AVFrame`.
4. `libavcodec` encodes the frame and `libavformat` writes the MP4.

The encoder is `h264_nvenc` (which fits the RTX 3050), with automatic
fallback to `libx264` when using `--encoder auto`. Readback is
synchronous — fence wait, then host-visible buffer — with no async
readback. Because frame `i` depends only on `t = i / fps`, never on
wall-clock time or vsync, the 10 s / 300-frame output is
deterministic.
