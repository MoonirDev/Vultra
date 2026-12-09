#include "vultra/addon/abi.h"

#include <cstdio>
#include <new>

namespace {

struct State {
    const VultraHostApiV1* api;
};

const VultraAddonInfo kInfo = {
    sizeof(VultraAddonInfo),
    VULTRA_ADDON_ABI_VERSION,
    "com.example.telemetry",
    "Example Telemetry",
    "1.0.0",
};

} // namespace

VULTRA_ADDON_EXPORT const VultraAddonInfo* VultraAddonQuery(void) { return &kInfo; }

VULTRA_ADDON_EXPORT int VultraAddonInitialize(const VultraHostApiV1* api, void** state) {
    if (api == nullptr || state == nullptr) return -1;
    if (api->struct_size < sizeof(VultraHostApiV1) ||
        api->abi_version != VULTRA_ADDON_ABI_VERSION ||
        api->has_permission == nullptr || api->read_telemetry == nullptr ||
        api->log == nullptr) {
        return -2;
    }
    auto* value = new (std::nothrow) State{api};
    if (value == nullptr) return -3;
    *state = value;
    api->log(api->user, 0, "example-telemetry initialized");
    return 0;
}

VULTRA_ADDON_EXPORT int VultraAddonRun(void* state, const char* request_json,
                                       char* response_json, size_t response_size) {
    if (state == nullptr || response_json == nullptr || response_size == 0) return -1;
    (void)request_json;
    const auto* value = static_cast<const State*>(state);
    const auto* api = value->api;

    const int telemetry_granted =
        api->has_permission(api->user, "telemetry.read") ? 1 : 0;
    const int process_granted =
        api->has_permission(api->user, "process.spawn") ? 1 : 0;
    char telemetry[512] = "null";
    if (telemetry_granted) {
        if (api->read_telemetry(api->user, telemetry, sizeof(telemetry)) != 0) {
            std::snprintf(telemetry, sizeof(telemetry), "null");
        }
    }

    const int written = std::snprintf(
        response_json, response_size,
        "{\"addon\":\"com.example.telemetry\",\"abi_version\":%u,"
        "\"telemetry_granted\":%s,\"process_granted\":%s,\"telemetry\":%s}",
        VULTRA_ADDON_ABI_VERSION, telemetry_granted ? "true" : "false",
        process_granted ? "true" : "false", telemetry);
    if (written < 0 || static_cast<size_t>(written) >= response_size) return -3;
    return 0;
}

VULTRA_ADDON_EXPORT void VultraAddonShutdown(void* state) {
    auto* value = static_cast<State*>(state);
    if (value != nullptr) {
        value->api->log(value->api->user, 0, "example-telemetry shutting down");
        delete value;
    }
}
