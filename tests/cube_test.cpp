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
    // Each quad is two triangles (6 vertices), so 210 quads x 6 = 1260.
    CHECK(mesh.cubieCount == 26);
    CHECK(mesh.stickerCount == 54);
    CHECK(mesh.indices.empty());
    CHECK(mesh.vertices.size() == 1260);
    CHECK(mesh.vertices.size() == (26 * 6 + 54) * 6);
    CHECK(mesh.vertices.size() % 3 == 0);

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

    // 26 x 36 black box vertices; 9 stickers x 6 vertices = 54 per colour.
    CHECK(blackVertexCount == 936);
    for (std::size_t count : stickerVertexCounts) {
        CHECK(count == 54);
    }

    // Regression: the renderer uses VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, so
    // vertices are consumed in consecutive triples. Every triple must be a
    // single non-degenerate, correctly-wound face triangle: all three
    // vertices share one normal and one colour, and the geometric normal
    // (b-a) x (c-a) must point along the stored normal. A 4-vertex quad
    // would fail this -- its leftover vertex joins the next quad and
    // produces cross-face triangles.
    for (std::size_t t = 0; t + 2 < mesh.vertices.size(); t += 3) {
        const cube::Vertex& a = mesh.vertices[t];
        const cube::Vertex& b = mesh.vertices[t + 1];
        const cube::Vertex& c = mesh.vertices[t + 2];
        CHECK(a.normal == b.normal && b.normal == c.normal);
        CHECK(a.color == b.color && b.color == c.color);
        const std::array<float, 3> ab{b.position[0] - a.position[0],
                                      b.position[1] - a.position[1],
                                      b.position[2] - a.position[2]};
        const std::array<float, 3> ac{c.position[0] - a.position[0],
                                      c.position[1] - a.position[1],
                                      c.position[2] - a.position[2]};
        const std::array<float, 3> cross{
            ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2],
            ab[0] * ac[1] - ab[1] * ac[0]};
        const float length = std::sqrt(cross[0] * cross[0] + cross[1] * cross[1] +
                                       cross[2] * cross[2]);
        CHECK(length > 0.0f);  // non-degenerate
        if (length > 0.0f) {
            const float alignment = (cross[0] * a.normal[0] + cross[1] * a.normal[1] +
                                     cross[2] * a.normal[2]) /
                                    length;
            CHECK(alignment > 0.999f);  // CCW about the stored normal
        }
    }

    if (failures != 0) {
        std::cerr << failures << " cube_test check(s) failed\n";
        return 1;
    }
    std::cout << "cube_test: 26 cubies, 54 stickers, 1260 vertices (420 triangles), "
                 "54 vertices per colour, 936 black -- all checks passed\n";
    return 0;
}
