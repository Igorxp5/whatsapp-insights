# Plan: 3×3 Rubik's Cube Video Renderer (SDL3 + Vulkan + FFmpeg)

## 1. Goal

A small C++20 program that renders a rotating 3×3 Rubik's cube on the
selected GPU (the NVIDIA RTX 3050 Laptop GPU by default) using **SDL3 +
Vulkan**, captures every frame off-screen, and encodes a **10-second MP4
video** using the **FFmpeg development libraries (headers)**, not the
`ffmpeg` CLI.

Default output: `cube.mp4`, 1280×720, 30 fps, 300 frames, H.264.

## 2. Verified environment (checked before writing this plan)

| Component | Status on this machine |
|---|---|
| OS / GPU | Fedora 44, NVIDIA GeForce RTX 3050 Laptop GPU, 4 GiB VRAM, CUDA 8.6, driver 620.85.02 |
| Vulkan | Headers 1.4.341, loader 1.4.341, `vulkaninfo` works. Enumeration on this machine: `0` = Intel UHD iGPU, `1` and `2` = two identical NVIDIA RTX 3050 entries, `3` = llvmpipe (CPU). Device selection is therefore explicit — see `--device` in §3.9. |
| SDL3 | `SDL3-devel` 3.4.22 installed, `pkg-config --modversion sdl3` works. |
| Vulkan shaders | `glslc` (glslc-2026.1) and `glslangValidator` installed. |
| FFmpeg | `ffmpeg-devel` 8.1.4 installed — `libavcodec`, `libavformat`, `libavutil`, `libswscale` headers under `/usr/include/ffmpeg/` and pkg-config files present. |
| Math library | No GLM. The plan uses a small hand-rolled `math.h` instead of adding a dependency. |
| Build tools | CMake, g++ present. |

## 3. Design decisions

1. **Off-screen rendering, not swapchain capture.** Each frame is rendered
   to a `VkImage` (color + depth) instead of presenting to the screen.
   The image is copied to a host-visible buffer, read back as RGBA, and
   handed to FFmpeg. This makes the 10 s / 300-frame output deterministic
   (frame `i` depends only on `t = i / fps`, never on wall-clock time or
   vsync). An optional `--preview` mode additionally blits the off-screen
   image to an SDL3 Vulkan swapchain so the render can be watched live.
2. **SDL3 is the windowing/Vulkan entry point.** `SDL_Vulkan_LoadLibrary`,
   `SDL_GetVulkanInstanceExtensions`, and (preview only)
   `SDL_Vulkan_CreateSurface` are used. In the default headless mode no
   surface/swapchain is created at all.
3. **Raw Vulkan (`vulkan.h`), Vulkan 1.3, no Vulkan-Hpp, no VMA.**
   The scene is tiny (~1 k vertices), so a few hand-written buffer helpers
   (device-local via a staging buffer, host-visible for readback) suffice.
4. **One graphics pipeline, one mesh, push constants.** Vertex layout:
   `position` (vec3), `normal` (vec3), `color` (vec3). Push constants
   carry `model`, `view`, `projection`. Fragment shader does simple
   Lambert lighting from a fixed light direction — no textures.
5. **Geometry generated on the CPU.** 26 cubies (the invisible centre
   core is skipped). Each cubie gets a black plastic box; surface cubies
   additionally get inset, slightly offset coloured sticker quads:
   54 stickers total (9 per face). Standard colour scheme: white top,
   yellow bottom, red front, orange back, green right, blue left.
6. **Animation is whole-cube rotation only (v1).** The cube spins about
   Y (one revolution every 5 s) with a gentle oscillating X tilt;
   the camera is fixed at a 3/4 angle. Face-turn / scramble animation is
   explicitly out of scope for v1 (possible follow-up: per-layer transforms).
7. **FFmpeg encodes in-process.** Readback RGBA → `libswscale` →
   `AVFrame` (yuv420p) → `libavcodec` → `libavformat` writes the MP4.
   Encoder: `h264_nvenc` (fits the RTX 3050) with automatic fallback to
   `libx264`. No audio track in v1.
8. **Shaders compiled at build time.** `glslc` compiles `shaders/*.glsl`
   to SPIR-V via a CMake custom command; the renderer loads the `.spv`
   files at start-up (paths baked in by CMake).
9. **GPU selection via `--device`, with a NVIDIA default.** `main.cpp`
   passes the selector to `Renderer`, which enumerates devices with
   `vkEnumeratePhysicalDevices` and resolves it as follows:
   - No `--device`: pick the first `PHYSICAL_DEVICE_TYPE_DISCRETE_GPU`
     with vendor `0x10DE` (NVIDIA) that has a graphics queue family;
     fall back to the first device with a graphics queue.
   - `--device <index>`: 0-based enumeration index (e.g. `--device 1`
     on this machine). Unambiguous — use it to pick between the two
     identical RTX 3050 entries.
   - `--device <name>`: case-insensitive substring of
     `VkPhysicalDeviceProperties::deviceName` (e.g. `--device "RTX 3050"`,
     `--device UHD`, `--device llvmpipe`). First match wins; if more than
     one device matches, print a warning naming the one chosen.
   The selected device must have a graphics queue family (and a present
   queue family when `--preview` is used). On no match or a device
   without a usable queue, fail fast and print the enumerated device
   list. A `--list-devices` flag prints index, vendor, type, and name for
   every enumerated device and exits before creating a window or
   renderer. Encoding is unaffected: `--device` only chooses the
   rendering GPU, not the FFmpeg encoder.

## 4. File structure

```
gpu-cpp-impl/
├── PLAN.md                      # This plan.
├── CMakeLists.txt               # Build definition: SDL3, Vulkan, FFmpeg
│                                # (pkg-config), glslc shader compilation,
│                                # executable target `cube_video`, CTest.
├── .gitignore                   # build/, output videos (*.mp4).
├── README.md                    # (written with the implementation)
│                                # Build/run instructions, CLI reference.
├── shaders/
│   ├── cube.vert                # Vertex shader: push-constant MVP,
│                                # passes world position, normal, colour.
│   └── cube.frag                # Fragment shader: Lambert lighting +
│                                # sticker/case colour from the vertex colour.
├── src/
│   ├── main.cpp                 # Entry point. Parses CLI options
│                                # (--device, --list-devices, ...), owns
│                                # the frame loop: for each of the 300
│                                # frames, compute animation time, render,
│                                # encode.
│   ├── math.h                   # Minimal header-only Vec3 / Mat4 helpers
│                                # (identity, multiply, translation,
│                                # rotation X/Y, perspective, lookAt).
│                                # Replaces GLM (not installed).
│   ├── cube.h / cube.cpp        # Cube geometry generation. Defines the
│                                # Vertex struct and buildCubeMesh(), which
│                                # emits the 26 cubies + 54 stickers as an
│                                # indexed (or triangle-soup) vertex list
│                                # plus colour constants.
│   ├── renderer.h / renderer.cpp
│                                # All Vulkan code: instance, device
│                                # selection (--device selector or the
│                                # default NVIDIA heuristic, §3.9),
│                                # off-screen colour/depth images,
│                                # vertex buffer, pipeline, command
│                                # buffers, renderFrame(t) -> host RGBA
│                                # pixels, and optional swapchain
│                                # presentation for --preview. Holds
│                                # SDL3 window creation.
│   └── video_encoder.h / video_encoder.cpp
│                                # FFmpeg wrapper: opens the output file,
│                                # picks h264_nvenc / libx264, converts
│                                # RGBA -> yuv420p with libswscale, encodes
│                                # frames, writes packets, flushes on close.
└── tests/
    └── cube_test.cpp            # Small standalone CTest test (no framework):
                                 # checks mesh invariants — 54 stickers,
                                 # 26 cubies, every sticker has a valid
                                 # colour/normal, finite vertex positions.
```

Rationale for the split: `cube.cpp` is pure CPU geometry (testable without
a GPU), `renderer.cpp` is the only file that knows Vulkan/SDL, and
`video_encoder.cpp` is the only file that includes FFmpeg headers.
`main.cpp` only wires them together.

## 5. Data flow per frame

```
main: t = frame_index / fps
  └─> Renderer::renderFrame(modelMatrix(t), view, proj)
        draw cube mesh -> off-screen VkImage
        copyImageToBuffer -> host-visible buffer, wait on fence
        return std::vector<uint8_t> RGBA pixels (width*height*4)
  └─> VideoEncoder::encodeFrame(rgba)
        libswscale: RGBA -> yuv420p AVFrame
        avcodec_send_frame / avcodec_receive_packet
        av_write_frame -> cube.mp4
(300 iterations) -> VideoEncoder::close(): flush encoder, av_write_trailer
```

## 6. Build and run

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

Expected CLI options: `--output <file>`, `--width`, `--height`, `--fps`,
`--duration` (seconds), `--encoder auto|nvenc|x264`, `--preview`,
`--validation` (Vulkan debug utils; Debug builds only),
`--device <index|name-substring>` (GPU to render on; default: first
discrete NVIDIA device — see §3.9), `--list-devices` (print the
enumerated devices and exit).

## 7. Implementation order

1. **M1 — Static cube.** `math.h`, `cube.cpp`, `renderer.cpp` (no FFmpeg
   yet): render one frame to the off-screen image and dump it as a PNG
   via `stb_image_write`-free path (or save raw RGBA) to eyeball geometry.
   Pass `tests/cube_test.cpp`.
2. **M2 — Animation + preview.** Rotation from frame time; optional
   `--preview` swapchain blit/present.
3. **M3 — Encoding.** `video_encoder.cpp`; render the full 300 frames to
   `cube.mp4` headless. Verify with `ffprobe`.
4. **M4 — Polish.** `--validation` clean run, README, remove M1 debug dump.

## 8. Risks and pitfalls

- **Wrong GPU picked:** the Intel iGPU enumerates first, and the RTX 3050
  appears twice with an identical name, so “first device” and name-only
  matching are both ambiguous. `--device <index>` is the unambiguous form;
  name matching takes the first match and warns when several match; an
  unmatched or unusable `--device` fails fast with the device list printed.
- **NVENC availability:** `h264_nvenc` depends on the NVIDIA driver, not
  just the binary; the `auto` fallback to `libx264` must be real, not
  aspirational.
- **Readback synchronisation:** image layout transitions
  (`COLOR_ATTACHMENT_OPTIMAL` → `TRANSFER_SRC_OPTIMAL`), a fence wait, and
  a host-visible buffer are required before touching the pixels — no
  async readback in v1 (correctness over speed).
- **Colour:** render target `VK_FORMAT_R8G8B8A8_UNORM`; swscale converts
  to limited-range yuv420p by default, which is what `h264_nvenc` expects.
- **Swapchain only in preview mode:** keeping the default path surface-free
  avoids resize handling entirely for video production.

## 9. Acceptance criteria

- `cmake --build build` succeeds on a clean tree.
- `./build/cube_video` produces a 10.0 s, 1280×720, 30 fps H.264 MP4
  (`ffprobe` confirms frame count = 300) and renders on the NVIDIA GPU
  by default.
- `--list-devices` lists all four enumerated devices (Intel, two RTX 3050
  entries, llvmpipe) and exits; `--device 0` renders on the Intel iGPU
  instead; `--device "RTX 3050"` renders on the first NVIDIA match with a
  multi-match warning; `--device bogus` exits non-zero with the device
  list printed.
- The cube is visibly rotating and all six colours appear; frames are
  well-formed (no torn/black frames).
- `ctest` passes; `--validation` run reports no Vulkan errors.
