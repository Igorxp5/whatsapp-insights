#include "../src/renderer.h"

// T0 stub: exercise the frozen header/linkage, assert nothing yet.
// T3 implements the real renderer checks.
int main() {
    const std::vector<cube::DeviceInfo> devices = cube::Renderer::listDevices();
    (void)devices;
    return 0;
}
