#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>

#include "../src/cube.h"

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

bool near(float a, float b, float eps = 1e-5f) {
    return std::fabs(a - b) <= eps;
}

bool colorEquals(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return near(a[0], b[0]) && near(a[1], b[1]) && near(a[2], b[2]);
}

}  // namespace

int main() {
    const cube::Mesh mesh = cube::buildCubeMesh();

    // Counts: 26 cubies, 54 stickers, triangle soup with no index buffer.
    CHECK(mesh.cubieCount == 26);
    CHECK(mesh.stickerCount == 54);
    CHECK(mesh.indices.empty());
    // 26 cubies x 24 box vertices + 54 stickers x 4 vertices.
    CHECK(mesh.vertices.size() == 840);
    CHECK(mesh.vertices.size() == 26 * 24 + 54 * 4);

    const std::array<float, 3> kBlack{0.0f, 0.0f, 0.0f};
    const std::array<std::array<float, 3>, 6> kStickerColors{{
        {1.0f, 1.0f, 1.0f},  // white (top, +Y)
        {1.0f, 1.0f, 0.0f},  // yellow (bottom, -Y)
        {1.0f, 0.0f, 0.0f},  // red (front, +Z)
        {1.0f, 0.5f, 0.0f},  // orange (back, -Z)
        {0.0f, 1.0f, 0.0f},  // green (right, +X)
        {0.0f, 0.0f, 1.0f},  // blue (left, -X)
    }};

    std::array<std::size_t, 6> stickerVertexCounts{};
    std::size_t blackVertexCount = 0;

    for (const cube::Vertex& vert : mesh.vertices) {
        // Positions: finite and within +/-1.51 (outer sticker plane at 1.501).
        for (float component : vert.position) {
            CHECK(std::isfinite(component));
            CHECK(component >= -1.51f && component <= 1.51f);
        }
        for (float component : vert.color) {
            CHECK(std::isfinite(component));
            CHECK(component >= 0.0f && component <= 1.0f);
        }

        // Normals: unit length and axis-aligned.
        const float lengthSquared = vert.normal[0] * vert.normal[0] +
                                    vert.normal[1] * vert.normal[1] +
                                    vert.normal[2] * vert.normal[2];
        CHECK(near(std::sqrt(lengthSquared), 1.0f));
        std::size_t nonZeroComponents = 0;
        for (float component : vert.normal) {
            CHECK(near(std::fabs(component), 0.0f) ||
                  near(std::fabs(component), 1.0f));
            if (!near(component, 0.0f)) {
                ++nonZeroComponents;
            }
        }
        CHECK(nonZeroComponents == 1);

        if (colorEquals(vert.color, kBlack)) {
            ++blackVertexCount;
            continue;
        }

        // Coloured vertices are stickers: exactly one of the six colours,
        // lying on a plane 1.501 out along their (axis-aligned) normal.
        bool matchedColor = false;
        for (std::size_t i = 0; i < kStickerColors.size(); ++i) {
            if (colorEquals(vert.color, kStickerColors[i])) {
                matchedColor = true;
                ++stickerVertexCounts[i];
            }
        }
        CHECK(matchedColor);
        if (matchedColor) {
            float alongNormal = 0.0f;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                alongNormal += vert.position[axis] * vert.normal[axis];
            }
            CHECK(near(alongNormal, 1.501f));
        }
    }

    // 26 x 24 black box vertices; 9 stickers x 4 vertices = 36 per colour.
    CHECK(blackVertexCount == 624);
    for (std::size_t count : stickerVertexCounts) {
        CHECK(count == 36);
    }

    if (failures != 0) {
        std::cerr << failures << " cube_test check(s) failed\n";
        return 1;
    }
    std::cout << "cube_test: 26 cubies, 54 stickers, 840 vertices, "
                 "36 vertices per colour, 624 black -- all checks passed\n";
    return 0;
}
