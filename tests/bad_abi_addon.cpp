#include "vultra/addon/abi.h"

// Negative fixture: reports an unsupported ABI version so the host must reject
// it before initialization. It never performs any real work.
namespace {
const VultraAddonInfo kInfo = {sizeof(VultraAddonInfo), VULTRA_ADDON_ABI_VERSION + 1,
                               "com.example.badabi", "Bad ABI", "1.0.0"};
}

VULTRA_ADDON_EXPORT const VultraAddonInfo* VultraAddonQuery(void) { return &kInfo; }

VULTRA_ADDON_EXPORT int VultraAddonInitialize(const VultraHostApiV1*, void** state) {
    if (state != nullptr) *state = nullptr;
    return -1;
}

VULTRA_ADDON_EXPORT int VultraAddonRun(void*, const char*, char* response,
                                       size_t response_size) {
    if (response != nullptr && response_size > 0) response[0] = '\0';
    return -1;
}

VULTRA_ADDON_EXPORT void VultraAddonShutdown(void*) {}
