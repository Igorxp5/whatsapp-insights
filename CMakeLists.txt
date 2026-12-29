cmake_minimum_required(VERSION 3.24)

project(cube_video LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

include(CTest)

find_package(SDL3 REQUIRED)
find_package(Vulkan REQUIRED)

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavcodec
    libavformat
    libavutil
    libswscale)

# --- Shaders: compile GLSL to SPIR-V with glslc at build time. ---
find_program(GLSLC_EXECUTABLE glslc REQUIRED)

set(SHADER_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_DIR})

add_custom_command(
    OUTPUT ${SHADER_DIR}/cube.vert.spv
    COMMAND ${GLSLC_EXECUTABLE} -fshader-stage=vertex
            ${CMAKE_CURRENT_SOURCE_DIR}/shaders/cube.vert
            -o ${SHADER_DIR}/cube.vert.spv
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/cube.vert
    COMMENT "Compiling cube.vert to SPIR-V"
    VERBATIM)

add_custom_command(
    OUTPUT ${SHADER_DIR}/cube.frag.spv
    COMMAND ${GLSLC_EXECUTABLE} -fshader-stage=fragment
            ${CMAKE_CURRENT_SOURCE_DIR}/shaders/cube.frag
            -o ${SHADER_DIR}/cube.frag.spv
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/cube.frag
    COMMENT "Compiling cube.frag to SPIR-V"
    VERBATIM)

add_custom_target(cube_shaders
    DEPENDS ${SHADER_DIR}/cube.vert.spv ${SHADER_DIR}/cube.frag.spv)

# Absolute path of the generated .spv directory, used by renderer.cpp.
add_compile_definitions(CUBE_SHADER_DIR="${SHADER_DIR}")

# --- Main executable. ---
add_executable(cube_video
    src/main.cpp
    src/cube.cpp
    src/renderer.cpp
    src/video_encoder.cpp)
target_include_directories(cube_video PRIVATE src)
target_link_libraries(cube_video PRIVATE
    SDL3::SDL3
    Vulkan::Vulkan
    PkgConfig::FFMPEG)
add_dependencies(cube_video cube_shaders)

# --- Tests (standalone, no test framework). ---
add_executable(cube_test
    tests/cube_test.cpp
    src/cube.cpp)
target_include_directories(cube_test PRIVATE src)
add_test(NAME cube_test COMMAND cube_test)

add_executable(renderer_test
    tests/renderer_test.cpp
    src/renderer.cpp)
target_include_directories(renderer_test PRIVATE src)
target_link_libraries(renderer_test PRIVATE
    SDL3::SDL3
    Vulkan::Vulkan)
add_test(NAME renderer_test COMMAND renderer_test)

add_executable(encoder_test
    tests/encoder_test.cpp
    src/video_encoder.cpp)
target_include_directories(encoder_test PRIVATE src)
target_link_libraries(encoder_test PRIVATE
    PkgConfig::FFMPEG)
add_test(NAME encoder_test COMMAND encoder_test)
