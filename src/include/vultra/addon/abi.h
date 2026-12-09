#pragma once

#include <stddef.h>
#include <stdint.h>

// Versioned C ABI for process-isolated native addons.
//
// The launcher and game processes must never load this ABI. Only the separate
// vultra_addon_host executable calls LoadLibrary and invokes these exports.
// Process isolation contains crashes and keeps addon code out of the launcher;
// it is not an OS sandbox. Permissions are API-level capability declarations,
// not filesystem/network restrictions.

#ifdef __cplusplus
extern "C" {
#endif

#define VULTRA_ADDON_ABI_VERSION 1u

typedef struct VultraHostApiV1 {
    uint32_t struct_size;
    uint32_t abi_version;
    void* user;

    // Returns 1 only when the addon manifest requests this permission and the
    // host invocation explicitly granted it.
    int (*has_permission)(void* user, const char* permission_id);

    // Capability-gated telemetry. Returns 0 on success, -2 when telemetry.read
    // is unavailable and -3 when the buffer is too small.
    int (*read_telemetry)(void* user, char* buffer, size_t buffer_size);

    // Diagnostic log; level 0=info, 1=warn, 2=error.
    void (*log)(void* user, int level, const char* message);
} VultraHostApiV1;

typedef struct VultraAddonInfo {
    uint32_t struct_size;
    uint32_t abi_version;
    const char* id;
    const char* name;
    const char* version;
} VultraAddonInfo;

typedef const VultraAddonInfo* (*VultraAddonQueryFn)(void);
typedef int (*VultraAddonInitializeFn)(const VultraHostApiV1* api, void** state);
typedef int (*VultraAddonRunFn)(void* state, const char* request_json, char* response_json,
                                size_t response_size);
typedef void (*VultraAddonShutdownFn)(void* state);

#if defined(_WIN32)
#if defined(__cplusplus)
#define VULTRA_ADDON_EXPORT extern "C" __declspec(dllexport)
#else
#define VULTRA_ADDON_EXPORT __declspec(dllexport)
#endif
#else
#if defined(__cplusplus)
#define VULTRA_ADDON_EXPORT extern "C" __attribute__((visibility("default")))
#else
#define VULTRA_ADDON_EXPORT __attribute__((visibility("default")))
#endif
#endif

#ifdef __cplusplus
} // extern "C"
#endif
