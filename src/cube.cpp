#include "cube.h"

namespace cube {
namespace {

// One axis-aligned face. (u, v, normal) is a right-handed triple
// (u x v == normal), so corners emitted as
//   -u-v, +u-v, +u+v, -u+v
// wind counter-clockwise when viewed from outside the face.
struct FaceDef {
    std::array<float, 3> normal;
    std::array<float, 3> u;
    std::array<float, 3> v;
    std::array<float, 3> color;  // sticker colour; boxes use black
};

constexpr std::array<float, 3> kBlack{0.0f, 0.0f, 0.0f};

constexpr std::array<FaceDef, 6> kFaces{{
    // +X right: green
    FaceDef{{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f},
            {0.0f, 1.0f, 0.0f}},
    // -X left: blue
    FaceDef{{-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f},
            {0.0f, 0.0f, 1.0f}},
    // +Y top: white
    FaceDef{{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f},
            {1.0f, 1.0f, 1.0f}},
    // -Y bottom: yellow
    FaceDef{{0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
            {1.0f, 1.0f, 0.0f}},
    // +Z front: red
    FaceDef{{0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
            {1.0f, 0.0f, 0.0f}},
    // -Z back: orange
    FaceDef{{0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
            {1.0f, 0.5f, 0.0f}},
}};

// Appends one quad as two triangles (6 vertices, no index buffer) for a
// face of a cubie. The pipeline uses VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
// so a 4-vertex quad would be drawn as a single triangle plus a stray
// cross-face triangle built from the leftover vertex; every quad must be
// expanded to the triangles (0,1,2) and (0,2,3).
// `offset` is the distance from the cubie centre along the face normal
// (0.5 for the box face, 0.501 for a sticker) and `half` is the half
// extent of the quad in the tangent directions.
void appendQuad(std::vector<Vertex>& vertices,
                const std::array<float, 3>& center, const FaceDef& face,
                float offset, float half, const std::array<float, 3>& color) {
    const std::array<float, 3> base{center[0] + face.normal[0] * offset,
                                    center[1] + face.normal[1] * offset,
                                    center[2] + face.normal[2] * offset};
    // Signs for (-u-v, +u-v, +u+v, -u+v), in CCW order about the normal.
    constexpr std::array<std::array<float, 2>, 4> signs{{
        {-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f},
    }};
    std::array<Vertex, 4> corners{};
    for (std::size_t i = 0; i < signs.size(); ++i) {
        const auto& sign = signs[i];
        corners[i].position = {base[0] + face.u[0] * sign[0] * half +
                                   face.v[0] * sign[1] * half,
                               base[1] + face.u[1] * sign[0] * half +
                                   face.v[1] * sign[1] * half,
                               base[2] + face.u[2] * sign[0] * half +
                                   face.v[2] * sign[1] * half};
        corners[i].normal = face.normal;
        corners[i].color = color;
    }
    vertices.push_back(corners[0]);
    vertices.push_back(corners[1]);
    vertices.push_back(corners[2]);
    vertices.push_back(corners[0]);
    vertices.push_back(corners[2]);
    vertices.push_back(corners[3]);
}

}  // namespace

Mesh buildCubeMesh() {
    Mesh mesh;
    // Upper bound: 26 cubies x 6 faces x 6 vertices + 54 stickers x 6.
    mesh.vertices.reserve(26 * 36 + 54 * 6);

    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            for (int z = -1; z <= 1; ++z) {
                if (x == 0 && y == 0 && z == 0) {
                    continue;  // invisible centre core
                }
                const std::array<float, 3> center{static_cast<float>(x),
                                                  static_cast<float>(y),
                                                  static_cast<float>(z)};

                // Black plastic box: half-extent 0.5, so the whole cube
                // spans -1.5..+1.5.
                for (const FaceDef& face : kFaces) {
                    appendQuad(mesh.vertices, center, face, 0.5f, 0.5f, kBlack);
                }
                ++mesh.cubieCount;

                // Sticker on every exposed face (cubie coordinate +/-1
                // along the face normal), inset by half-extent 0.42 and
                // offset 0.501 along the normal, just above the box face.
                for (const FaceDef& face : kFaces) {
                    const float coord = center[0] * face.normal[0] +
                                        center[1] * face.normal[1] +
                                        center[2] * face.normal[2];
                    if (coord == 1.0f) {
                        appendQuad(mesh.vertices, center, face, 0.501f, 0.42f,
                                   face.color);
                        ++mesh.stickerCount;
                    }
                }
            }
        }
    }

    // Triangle soup: 6 vertices per quad, indices stay empty.
    return mesh;
}

}  // namespace cube
