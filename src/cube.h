#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cube {

struct Vertex {
    std::array<float, 3> position;  // shader location 0
    std::array<float, 3> normal;    // shader location 1
    std::array<float, 3> color;     // shader location 2
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::size_t cubieCount = 0;    // expected: 26
    std::size_t stickerCount = 0;  // expected: 54
};

Mesh buildCubeMesh();

}  // namespace cube
