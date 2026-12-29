#include "../src/video_encoder.h"

// T0 stub: exercise the frozen header/linkage, assert nothing yet.
// T4 implements the real encoder checks.
int main() {
    cube::VideoEncoder encoder(cube::VideoEncoderOptions{});
    encoder.close();
    return 0;
}
