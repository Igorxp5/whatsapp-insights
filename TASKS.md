# Tasks: 3×3 Rubik's Cube Video Renderer

Breakdown of `PLAN.md` into parallelisable work. The rule that makes
parallel work possible: **one owner per file, frozen interfaces first.**
Wave 1 tasks touch disjoint files and only depend on the headers frozen
in T01. Only T09 (integration) may edit more than one implementation file.

## How to work in parallel

- One branch per task, e.g. `task/T03-cube`, merged in wave order.
  Merge order within Wave 1 does not matter; merge T09 last.
- Do **not** edit another task's files, `CMakeLists.txt`, or a frozen
  header. If an interface needs to change, raise it in T09 instead of
  silently diverging.
- Each task must leave its own translation unit compiling and its own
  test passing before handoff. The whole program only has to link in T09.
- No new shared dependencies (no GLM, no VMA, no Vulkan-Hpp). The
  host round-trip for NVENC stays as planned — the GPU-resident
  DMA-BUF/CUDA path is out of scope for v1.

## Frozen interfaces (set by T01, do not change in Wave 1)

These signatures are the contract between tasks. They live in
`src/math.h`, `src/cube.h`, `src/renderer.h`, `src/video_encoder.h`
and the shader layout below.

```cpp
// src/math.h — namespace cube
struct Vec3 { float x, y, z; };                       // operators + - * (scalar)
struct Mat4 { float m[16]; };                         // column-major: m[col*4+row]
Mat4 identity();
Mat4 multiply(const Mat4& a, const Mat4& b);          // a * b
Mat4 translation(Vec3);
Mat4 rotationX(float radians);
Mat4 rotationY(float radians);
Mat4 perspective(float fovY, float aspect, float nearPlane, float farPlane);
// Vulkan clip space: y-down, depth range [0, 1]
Mat4 lookAt(Vec3 eye, Vec3 center, Vec3 up);

// src/cube.h — namespace cube
struct Vertex { std::array<float, 3> position;        // shader location 0
                std::array<float, 3> normal;           // shader location 1
                std::array<float, 3> color; };         // shader location 2
struct Mesh { std::vector<Vertex> vertices;
              std::vector<std::uint32_t> indices;
              std::size_t cubieCount = 0;             // expected: 26
              std::size_t stickerCount = 0;           // expected: 54
            };
Mesh buildCubeMesh();

// src/renderer.h — namespace cube
struct DeviceInfo { std::size_t index; std::uint32_t vendorId;
                    std::uint32_t deviceType; std::string name; };
struct RendererOptions { int width = 1280; int height = 720;
                         std::string device;           // "" = default heuristic
                         bool preview = false; bool validation = false; };
class Renderer {
  public:
    Renderer(const RendererOptions&, const Mesh&);    // uploads mesh, builds pipeline
    ~Renderer();
    // Returns RGBA8, row-major, top-left origin, width*height*4 bytes.
    std::vector<std::uint8_t> renderFrame(const Mat4& model,
                                          const Mat4& view, const Mat4& proj);
    static std::vector<DeviceInfo> listDevices(bool validation = false);
  private: /* all Vk* handles, owned exclusively by renderer.cpp */ };

// src/video_encoder.h — namespace cube
enum class EncoderKind { Auto, Nvenc, X264 };
struct VideoEncoderOptions { std::string outputPath = "cube.mp4";
                             int width = 1280; int height = 720; int fps = 30;
                             EncoderKind encoder = EncoderKind::Auto; };
class VideoEncoder {
  public:
    explicit VideoEncoder(const VideoEncoderOptions&); // opens file, picks codec
    ~VideoEncoder();                                   // flushes if not closed
    void encodeFrame(const std::uint8_t* rgba, std::size_t byteCount);
    void close();                                      // idempotent, flushes
  private: /* all AV* handles, owned exclusively by video_encoder.cpp */ };
```

Shader / push-constant layout (T04 and T05 must agree exactly):

```glsl
// cube.vert / cube.frag
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;
layout(push_constant) uniform PushConstants {
    mat4 model; mat4 view; mat4 proj;   // column-major, same order as Mat4
} push;
```

Build contract (T01): targets `cube_video`, `cube_test`, `math_test`,
`encoder_test`; `glslc` custom command generating `build/shaders/*.spv`;
compile definition `CUBE_SHADER_DIR` = absolute path of the generated
`.spv` directory, which `renderer.cpp` uses to load shaders.

## Dependency graph

```
T01 contracts & skeleton (builds with stubs)
   ├── T02 math.h + math_test          ─┐
   ├── T03 cube.cpp + cube_test        ─┤
   ├── T04 shaders                     ─┼──► T09 integration ──► T10 E2E ──► T11 polish
   ├── T05 renderer.cpp (core + preview)─┤
   ├── T06 video_encoder.cpp + test    ─┤
   ├── T07 main.cpp (CLI + loop)       ─┘
   └── T08 README draft (non-blocking)
```

## Wave 0 — foundation (sequential, do first)

### T01 — Contracts, build skeleton, stubs
- **Files:** `CMakeLists.txt`, `.gitignore`, `src/{math.h,cube.h,cube.cpp,
  renderer.h,renderer.cpp,video_encoder.h,video_encoder.cpp,main.cpp}`,
  `shaders/{cube.vert,cube.frag}`, `tests/{cube_test.cpp,math_test.cpp,
  encoder_test.cpp}`
- **Depends on:** nothing. **Parallel with:** nothing.
- **Deliverable:** frozen headers exactly as above; CMake finds SDL3,
  Vulkan, and the FFmpeg libs via pkg-config; `glslc` custom command;
  every `.cpp` is a minimal compiling stub (empty mesh, identity
  matrices, no-op renderer/encoder, `main` returning 0); every test
  asserts `true`. `cmake --build build` succeeds end-to-end.
- **Done when:** clean-tree build passes and the shader `.spv` files
  are generated. This is the only task allowed to create shared files.

## Wave 1 — parallel implementation (all independent after T01)

### T02 — `math.h`: Vec3 / Mat4
- **Files:** `src/math.h`, `tests/math_test.cpp`
- **Depends on:** T01. **Parallel with:** T03–T08.
- **Deliverable:** full implementation of the frozen API, including the
  Vulkan-convention `perspective` (y-down, depth `[0,1]`).
- **Done when:** `math_test` covers identity/multiply associativity,
  rotation of a known vector, `lookAt`/`perspective` spot checks, and
  passes via CTest.

### T03 — Cube geometry
- **Files:** `src/cube.cpp`, `tests/cube_test.cpp`
- **Depends on:** T01 (header only). **Parallel with:** T02, T04–T08.
- **Deliverable:** `buildCubeMesh()` emitting 26 black cubie boxes plus
  54 inset sticker quads (white top, yellow bottom, red front, orange
  back, green right, blue left), indexed.
- **Done when:** `cube_test` passes: `cubieCount == 26`,
  `stickerCount == 54`, all positions finite, all normals unit-length
  and axis-aligned, every sticker colour is one of the six cube colours.

### T04 — Shaders
- **Files:** `shaders/cube.vert`, `shaders/cube.frag`
- **Depends on:** T01 (layout contract only). **Parallel with:** T02, T03,
  T05–T08. No C++ needed.
- **Deliverable:** vertex shader (push-constant MVP, world-space
  position/normal passthrough) and fragment shader (Lambert lighting
  from a fixed light direction, colour from the vertex colour).
- **Done when:** both compile cleanly with
  `glslc -fshader-stage=...` to SPIR-V with no warnings.

### T05 — Vulkan renderer (core, then preview)
- **Files:** `src/renderer.cpp` only (header frozen by T01).
- **Depends on:** T01. **Parallel with:** T02–T04, T06–T08.
- **Deliverable, in two milestones by the same owner:**
  - **T05.1 Core:** instance (debug utils when `validation`), device
    selection per PLAN §3.9 (`--device` index / case-insensitive name
    substring, first-match-wins with multi-match warning, default =
    first discrete NVIDIA `0x10DE`, fail fast with device list printed),
    `listDevices()`, off-screen colour (`R8G8B8A8_UNORM`) + depth
    images, device-local vertex/index buffers via staging, single
    graphics pipeline, `renderFrame()` with correct layout transitions
    and fence-waited `copyImageToBuffer` readback.
  - **T05.2 Preview:** SDL window + `SDL_Vulkan_CreateSurface` +
    swapchain, blit off-screen image to swapchain image and present.
    Headless default must stay surface-free.
- **Done when:** T05.1 renders one deterministic frame to host RGBA
  (checked by T09/T10, e.g. a non-blank dump); T05.2 shows the cube in
  a live window under `--preview`; `--list-devices` prints all four
  devices on this machine and `--device bogus` exits non-zero.

### T06 — FFmpeg video encoder
- **Files:** `src/video_encoder.cpp`, `tests/encoder_test.cpp`
- **Depends on:** T01. **Parallel with:** T02–T05, T07, T08. No GPU needed.
- **Deliverable:** opens the output MP4, `h264_nvenc` by default with a
  real fallback to `libx264` for `EncoderKind::Auto`, RGBA → yuv420p
  via `libswscale`, `avcodec_send_frame`/`receive_packet` loop, flush
  + trailer on `close()`/destructor. No audio track.
- **Done when:** `encoder_test` encodes synthetic gradient frames and
  `ffprobe` confirms the right width/height/fps/codec and frame count.

### T07 — Entry point: CLI, animation, frame loop
- **Files:** `src/main.cpp` only.
- **Depends on:** T01. **Parallel with:** T02–T06, T08.
- **Deliverable:** all PLAN §6 options (`--output`, `--width`,
  `--height`, `--fps`, `--duration`, `--encoder`, `--preview`,
  `--validation`, `--device`, `--list-devices`); deterministic animation
  `t = frame / fps` — whole-cube Y rotation (1 rev / 5 s) plus
  oscillating X tilt, fixed 3/4 camera; loop of `duration * fps` frames
  (300 by default) calling `Renderer` then `VideoEncoder`, flushing at
  the end. `--list-devices` exits before creating window/renderer.
- **Done when:** `main` links against the real headers and argument
  errors (unknown flag, bad number) exit non-zero with usage text.

### T08 — README draft (non-blocking)
- **Files:** `README.md`
- **Depends on:** T01. **Parallel with:** everything.
- **Deliverable:** build/run instructions and CLI reference, drafted
  from `PLAN.md` only.
- **Done when:** a fresh reader can build and run the program from the
  README alone. Final pass happens in T11 — do not block Wave 1 on it.

## Wave 2 — integration and verification (sequential)

### T09 — Integration
- **Files:** any (this is the only Wave-2 task allowed to touch shared
  files, including `CMakeLists.txt` and frozen headers).
- **Depends on:** all Wave-1 tasks.
- **Deliverable:** merge all task branches, resolve any interface
  drift, fix link errors, and get a clean Release build with all
  tests passing.
- **Done when:** `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release &&
  cmake --build build -j && ctest --test-dir build` all pass on a
  clean tree.

### T10 — End-to-end verification
- **Files:** none (verification only; report findings back to T09/T11).
- **Depends on:** T09.
- **Checks:** default run produces a 10.0 s, 1280×720, 30 fps H.264
  MP4 with exactly 300 frames (`ffprobe`); cube visibly rotating with
  all six colours, no torn/black frames; `--device 0` renders on the
  Intel iGPU, `--device "RTX 3050"` warns about multiple matches,
  `--device bogus` fails with the device list; `--validation` run
  reports no Vulkan errors; `--preview` window displays.
- **Done when:** every PLAN §9 acceptance criterion is verified and
  recorded, with any failure returned as a fix task.

### T11 — Polish and final documentation
- **Files:** `README.md`, plus small cleanups only.
- **Depends on:** T10.
- **Deliverable:** remove any M1 debug frame dump, finalise the README
  against the real CLI, confirm the validation-clean run, leave the
  tree with `git status` clean apart from the intended files.
- **Done when:** PLAN §9 acceptance criteria all hold on a clean
  checkout build.

## Out of scope (all tasks)

Face-turn / scramble animation, textures, audio, async readback, and
the GPU-resident (DMA-BUF/CUDA interop) NVENC path. The host round-trip
(`VkImage` → host RGBA → `swscale` → `h264_nvenc`) is the v1 design.
