// Test-only ABI 3 live-render helper from before the external-shader path.
// It has the render/shared exports but no translator or validation exports, so
// external mode must reject it at load instead of silently using hand-written
// shaders through the pixel fallback.
#include <windows.h>

extern "C" __declspec(dllexport) unsigned VultraLiveRenderAbiVersion() {
    return 3;
}

extern "C" __declspec(dllexport) int VultraLiveRender(const char*, unsigned char*,
                                                     size_t, size_t*, char*,
                                                     size_t) {
    return 1;
}

extern "C" __declspec(dllexport) int VultraLiveRenderShared(
    const char*, void*, unsigned, unsigned, unsigned, unsigned long long, int,
    int, unsigned long long*, char*, size_t) {
    return 1;
}

extern "C" __declspec(dllexport) int VultraLiveRenderSharedGpu(
    const char*, void*, unsigned, unsigned, unsigned, unsigned long long, int,
    int, unsigned*, char*, size_t) {
    return 1;
}
