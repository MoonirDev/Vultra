// Test-only live-render helper with a deliberately unsupported ABI. The proxy
// loader must reject it once and keep rejecting it; it must never fall through
// to the resolved VultraLiveRender export after the ABI check fails.
#include <windows.h>

extern "C" __declspec(dllexport) unsigned VultraLiveRenderAbiVersion() {
    return 10;
}

extern "C" __declspec(dllexport) int VultraLiveRender(const char*, unsigned char*,
                                                     size_t, size_t*, char*,
                                                     size_t) {
    return 0;
}
