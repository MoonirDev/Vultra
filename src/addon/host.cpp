#include "vultra/addon/abi.h"
#include "vultra/addon/manifest.hpp"

#include "vultra/core/json.hpp"
#include "vultra/core/platform.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace json = vultra::json;
using vultra::addon::Manifest;

struct Arguments {
    fs::path manifest;
    std::vector<std::string> grants;
    std::string request = "{}";
};

struct HostState {
    const Manifest* manifest = nullptr;
    std::set<std::string> grants;
};

bool IsContained(const fs::path& directory, const fs::path& file) {
    std::error_code ec;
    const fs::path root = fs::weakly_canonical(directory, ec);
    if (ec) return false;
    const fs::path target = fs::weakly_canonical(file, ec);
    if (ec) return false;
    const fs::path relative = target.lexically_relative(root);
    if (relative.empty() || relative == "." || relative.is_absolute()) return false;
    for (const auto& part : relative) {
        if (part == "..") return false;
    }
    return true;
}

bool IsReparsePoint(const fs::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool HasManifestPermission(const Manifest& manifest, const std::string& id) {
    for (const auto permission : manifest.permissions) {
        if (vultra::addon::PermissionId(permission) == id) return true;
    }
    return false;
}

int HostHasPermission(void* user, const char* permission_id) {
    if (user == nullptr || permission_id == nullptr) return 0;
    const auto* state = static_cast<const HostState*>(user);
    const std::string id(permission_id);
    return HasManifestPermission(*state->manifest, id) && state->grants.count(id) != 0;
}

int HostReadTelemetry(void* user, char* buffer, size_t buffer_size) {
    if (!HostHasPermission(user, "telemetry.read")) return -2;
    constexpr const char* kTelemetry =
        "{\"source\":\"vultra_addon_host\",\"live_game_fps\":\"unavailable\","
        "\"benchmark\":\"not supplied\",\"gpu_temperature\":\"unavailable\"}";
    const size_t length = std::strlen(kTelemetry);
    if (buffer == nullptr || buffer_size <= length) return -3;
    std::memcpy(buffer, kTelemetry, length + 1);
    return 0;
}

void HostLog(void*, int level, const char* message) {
    if (message == nullptr) return;
    std::fprintf(stderr, "[addon:%d] %s\n", level, message);
}

json::Value StringArray(const std::vector<std::string>& values) {
    json::Value array = json::Value::Array{};
    for (const auto& value : values) array.Push(value);
    return array;
}

json::Value BaseResponse(const Arguments& args) {
    json::Value response = json::Value::Object{};
    response.Set("tool", "vultra_addon_host");
    response.Set("process_isolation", true);
    response.Set("host_pid", static_cast<uint64_t>(GetCurrentProcessId()));
    response.Set("manifest", args.manifest.string());
    response.Set("addon_loaded", false);
    response.Set("initialized", false);
    response.Set("loaded", false);
    response.Set("passed", false);
    response.Set("abi_version", static_cast<uint32_t>(VULTRA_ADDON_ABI_VERSION));
    response.Set("addon_id", "");
    response.Set("addon_name", "");
    response.Set("addon_version", "");
    response.Set("permissions", json::Value::Array{});
    response.Set("granted_permissions", StringArray(args.grants));
    response.Set("warnings", json::Value::Array{});
    response.Set("result", 0);
    response.Set("response", json::Value{});
    response.Set("error", "");
    return response;
}

void Emit(const json::Value& response) {
    const std::string text = json::Serialize(response, false);
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

bool ParseArguments(int argc, wchar_t** argv, Arguments* args, std::string* error) {
    if (args == nullptr) return false;
    for (int i = 1; i < argc; ++i) {
        const std::string option = vultra::platform::Utf8FromWide(argv[i]);
        if (option == "--manifest" && i + 1 < argc) {
            args->manifest = fs::path(argv[++i]);
        } else if (option == "--grant" && i + 1 < argc) {
            args->grants.push_back(vultra::platform::Utf8FromWide(argv[++i]));
        } else if (option == "--request" && i + 1 < argc) {
            args->request = vultra::platform::Utf8FromWide(argv[++i]);
        } else {
            if (error != nullptr) *error = "unknown or incomplete argument: " + option;
            return false;
        }
    }
    if (args->manifest.empty()) {
        if (error != nullptr) *error = "--manifest is required";
        return false;
    }
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    Arguments args;
    std::string argument_error;
    if (!ParseArguments(argc, argv, &args, &argument_error)) {
        json::Value response = json::Value::Object{};
        response.Set("tool", "vultra_addon_host");
        response.Set("passed", false);
        response.Set("error", argument_error);
        Emit(response);
        return 2;
    }

    json::Value response = BaseResponse(args);
    auto fail = [&](const std::string& error) {
        response.Set("error", error);
        Emit(response);
        return 0;
    };

    vultra::addon::LoadOptions options;
    for (const auto& grant : args.grants) {
        const auto permission = vultra::addon::ParsePermission(grant);
        if (!permission) return fail("unknown grant permission: " + grant);
        options.granted_permissions.push_back(*permission);
    }
    const auto loaded = vultra::addon::LoadManifestFile(args.manifest, options);
    response.Set("warnings", StringArray(loaded.warnings));
    if (!loaded.ok) return fail(loaded.error);

    std::vector<std::string> manifest_permissions;
    for (const auto permission : loaded.manifest.permissions) {
        manifest_permissions.push_back(std::string(vultra::addon::PermissionId(permission)));
    }
    response.Set("permissions", StringArray(manifest_permissions));
    response.Set("addon_id", loaded.manifest.id);
    response.Set("addon_name", loaded.manifest.name);
    response.Set("addon_version", loaded.manifest.version);

    if (loaded.manifest.entry_point.empty()) {
        return fail("manifest has no entry_point");
    }
    const fs::path addon_directory = fs::absolute(args.manifest).parent_path();
    const fs::path entry_path = addon_directory / loaded.manifest.entry_point;
    std::error_code ec;
    if (!fs::is_regular_file(entry_path, ec) || ec) {
        return fail("entry point is not a regular file: " + entry_path.string());
    }
    if (IsReparsePoint(entry_path) || !IsContained(addon_directory, entry_path)) {
        return fail("entry point escapes the addon directory");
    }

    const HMODULE module = LoadLibraryExW(
        entry_path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module == nullptr) {
        return fail("load-library-failed: " +
                    vultra::platform::FormatWindowsError(GetLastError()));
    }
    response.Set("addon_loaded", true);

    using QueryFn = const VultraAddonInfo* (*)();
    using InitializeFn = int (*)(const VultraHostApiV1*, void**);
    using RunFn = int (*)(void*, const char*, char*, size_t);
    using ShutdownFn = void (*)(void*);

    const auto query = reinterpret_cast<QueryFn>(GetProcAddress(module, "VultraAddonQuery"));
    const auto initialize =
        reinterpret_cast<InitializeFn>(GetProcAddress(module, "VultraAddonInitialize"));
    const auto run = reinterpret_cast<RunFn>(GetProcAddress(module, "VultraAddonRun"));
    const auto shutdown =
        reinterpret_cast<ShutdownFn>(GetProcAddress(module, "VultraAddonShutdown"));
    if (query == nullptr || initialize == nullptr || run == nullptr || shutdown == nullptr) {
        FreeLibrary(module);
        return fail("missing-export: VultraAddonQuery/Initialize/Run/Shutdown");
    }

    const VultraAddonInfo* info = query();
    if (info == nullptr || info->struct_size < sizeof(VultraAddonInfo)) {
        FreeLibrary(module);
        return fail("invalid-addon-info");
    }
    // Copy ABI metadata before unloading: the pointers belong to the DLL and
    // must not be dereferenced after FreeLibrary.
    const uint32_t addon_abi = info->abi_version;
    const std::string addon_id = info->id != nullptr ? info->id : "";
    const std::string addon_name = info->name != nullptr ? info->name : "";
    const std::string addon_version = info->version != nullptr ? info->version : "";
    response.Set("abi_version", addon_abi);
    if (addon_abi != VULTRA_ADDON_ABI_VERSION) {
        FreeLibrary(module);
        return fail("abi-version-mismatch: addon " + std::to_string(addon_abi) +
                    ", host " + std::to_string(VULTRA_ADDON_ABI_VERSION));
    }
    if (addon_id.empty() || addon_name.empty() || addon_version.empty()) {
        FreeLibrary(module);
        return fail("invalid-addon-info-strings");
    }
    response.Set("addon_id", addon_id);
    response.Set("addon_name", addon_name);
    response.Set("addon_version", addon_version);
    if (loaded.manifest.id != addon_id) {
        FreeLibrary(module);
        return fail("addon-id-mismatch: manifest " + loaded.manifest.id + ", binary " +
                    addon_id);
    }
    if (loaded.manifest.version != addon_version) {
        FreeLibrary(module);
        return fail("addon-version-mismatch: manifest " + loaded.manifest.version +
                    ", binary " + addon_version);
    }

    HostState host_state;
    host_state.manifest = &loaded.manifest;
    for (const auto& grant : args.grants) host_state.grants.insert(grant);
    VultraHostApiV1 api{};
    api.struct_size = sizeof(VultraHostApiV1);
    api.abi_version = VULTRA_ADDON_ABI_VERSION;
    api.user = &host_state;
    api.has_permission = &HostHasPermission;
    api.read_telemetry = &HostReadTelemetry;
    api.log = &HostLog;

    void* state = nullptr;
    const int init_result = initialize(&api, &state);
    response.Set("initialized", init_result == 0);
    if (init_result != 0) {
        FreeLibrary(module);
        return fail("initialization-failed: " + std::to_string(init_result));
    }

    char addon_response[8192] = {};
    const int run_result =
        run(state, args.request.c_str(), addon_response, sizeof(addon_response));
    response.Set("result", run_result);
    if (run_result != 0) {
        if (state != nullptr) shutdown(state);
        FreeLibrary(module);
        return fail("run-failed: " + std::to_string(run_result));
    }
    if (addon_response[0] != '\0') {
        std::string parse_error;
        const auto parsed = vultra::json::Parse(addon_response, &parse_error);
        if (parsed) {
            response.Set("response", *parsed);
        } else {
            response.Set("response", std::string(addon_response));
        }
    }
    response.Set("loaded", true);
    response.Set("passed", true);

    if (state != nullptr) shutdown(state);
    FreeLibrary(module);
    Emit(response);
    return 0;
}
