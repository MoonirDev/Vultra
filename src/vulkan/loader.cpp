#include "vultra/vulkan/loader.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/platform.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <optional>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::vk {
namespace {

#ifdef _WIN32

bool RegistryHasVulkanDrivers() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\Vulkan\\Drivers", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD index = 0;
    wchar_t name[1024];
    DWORD name_size = static_cast<DWORD>(std::size(name));
    bool has_value = false;
    // Values are the ICD JSON paths; any readable value counts.
    if (RegEnumValueW(key, index, name, &name_size, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
        has_value = true;
    }
    RegCloseKey(key);
    return has_value;
}

std::optional<std::filesystem::path> FindDriverStoreLoader() {
    wchar_t windows_dir[MAX_PATH] = {};
    const UINT length = GetWindowsDirectoryW(windows_dir, MAX_PATH);
    if (length == 0) return std::nullopt;
    const std::filesystem::path repository =
        std::filesystem::path(windows_dir) / L"System32" / L"DriverStore" / L"FileRepository";

    std::error_code ec;
    std::vector<std::filesystem::path> candidates;
    for (const auto& entry : std::filesystem::directory_iterator(repository, ec)) {
        if (ec) break;
        if (!entry.is_directory()) continue;
        const auto name = entry.path().filename().wstring();
        // Prefer display driver packages; avoid unrelated components.
        if (name.rfind(L"nv_dispi.inf_amd64_", 0) != 0 &&
            name.rfind(L"nvhm.inf_amd64_", 0) != 0 &&
            name.rfind(L"iigd_dch.inf_amd64_", 0) != 0 &&
            name.rfind(L"u0", 0) != 0 &&
            name.rfind(L"amd", 0) != 0) {
            continue;
        }
        const auto loader = entry.path() / L"vulkan-1-x64.dll";
        if (std::filesystem::exists(loader, ec)) {
            candidates.push_back(loader);
        }
    }
    if (candidates.empty()) return std::nullopt;
    std::sort(candidates.begin(), candidates.end());
    // Prefer the lexicographically last (normally the newest package suffix).
    return candidates.back();
}

std::optional<std::filesystem::path> FindIcdJsonNear(const std::filesystem::path& directory) {
    static const wchar_t* kNames[] = {
        L"nv-vk64.json",
        L"amdvlk64.json",
        L"amd_icd64.json",
        L"igvk64.json",
        L"intel_icd.x86_64.json",
        L"vulkan-icd.json",
    };
    std::error_code ec;
    for (const wchar_t* name : kNames) {
        const auto path = directory / name;
        if (std::filesystem::exists(path, ec)) return path;
    }
    // Fall back to any *vk64*.json in the package directory.
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (ec) break;
        if (!entry.is_regular_file()) continue;
        const auto filename = entry.path().filename().wstring();
        if (filename.find(L"vk64") != std::wstring::npos && entry.path().extension() == L".json") {
            return entry.path();
        }
    }
    return std::nullopt;
}

#endif

} // namespace

Loader::~Loader() {
#ifdef _WIN32
    if (module_) {
        FreeLibrary(static_cast<HMODULE>(module_));
        module_ = nullptr;
    }
#endif
}

bool Loader::Initialize(std::string* error) {
#ifdef _WIN32
    std::optional<std::filesystem::path> loader_path;
    if (const auto env = platform::GetEnv("VULTRA_VULKAN_LOADER"); env && !env->empty()) {
        loader_path = platform::WideFromUtf8(*env);
        if (!std::filesystem::exists(*loader_path)) {
            if (error) *error = "VULTRA_VULKAN_LOADER does not exist: " + *env;
            return false;
        }
    }

    HMODULE module = nullptr;
    if (loader_path) {
        module = LoadLibraryW(loader_path->c_str());
        if (!module) {
            if (error) {
                *error = "failed to load Vulkan loader '" + loader_path->string() + "': " +
                         platform::FormatWindowsError(GetLastError());
            }
            return false;
        }
    } else {
        module = LoadLibraryW(L"vulkan-1.dll");
        if (module) {
            loader_path = L"vulkan-1.dll";
        }
    }

    bool from_driver_store = false;
    if (!module) {
        const auto found = FindDriverStoreLoader();
        if (found) {
            module = LoadLibraryW(found->c_str());
            if (module) {
                loader_path = *found;
                from_driver_store = true;
            }
        }
    }
    if (!module) {
        if (error) {
            *error =
                "Vulkan loader not found. Install an up-to-date GPU driver, or set "
                "VULTRA_VULKAN_LOADER to a vulkan-1.dll. The system loader is not registered on this machine.";
        }
        return false;
    }

    module_ = module;
    loader_path_ = platform::Utf8FromWide(loader_path->wstring());

    if (from_driver_store) {
        // The development machine has NVIDIA's loader/ICD inside the DriverStore
        // but no HKLM\SOFTWARE\Khronos\Vulkan\Drivers registration. Point the
        // loader at the driver's ICD JSON for this process only.
        const bool has_registry_drivers = RegistryHasVulkanDrivers();
        const auto existing_driver_files = platform::GetEnv("VK_DRIVER_FILES");
        const auto existing_icd = platform::GetEnv("VK_ICD_FILENAMES");
        const bool env_has_driver = (existing_driver_files && !existing_driver_files->empty()) ||
                                    (existing_icd && !existing_icd->empty());
        if (!has_registry_drivers && !env_has_driver) {
            const auto dir = loader_path->parent_path();
            if (const auto icd = FindIcdJsonNear(dir)) {
                const auto icd_utf8 = platform::Utf8FromWide(icd->wstring());
                platform::SetEnv("VK_DRIVER_FILES", icd_utf8);
                platform::SetEnv("VK_ICD_FILENAMES", icd_utf8);
                driver_files_ = icd_utf8;
                log::Write(log::Level::Warn, "vulkan",
                           "no registered Vulkan ICDs; using driver package ICD for this process: " + icd_utf8);
            } else {
                log::Write(log::Level::Warn, "vulkan",
                           "driver package loader found but no ICD JSON was located next to it");
            }
        }
    }

    const auto get_instance_proc_addr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        GetProcAddress(module, "vkGetInstanceProcAddr"));
    if (!get_instance_proc_addr) {
        if (error) *error = "vulkan-1.dll does not export vkGetInstanceProcAddr";
        return false;
    }
    functions_.vkGetInstanceProcAddr = get_instance_proc_addr;

#define VULTRA_LOAD_GLOBAL(name)                                                        \
    functions_.name = reinterpret_cast<PFN_##name>(get_instance_proc_addr(nullptr, #name));
    VULTRA_VK_GLOBAL_FUNCTIONS(VULTRA_LOAD_GLOBAL)
#undef VULTRA_LOAD_GLOBAL

    if (!functions_.vkCreateInstance) {
        if (error) *error = "Vulkan loader does not provide vkCreateInstance";
        return false;
    }

    diagnostics_ = "loader=" + loader_path_;
    if (!driver_files_.empty()) diagnostics_ += "; driver=" + driver_files_;
    log::Write(log::Level::Info, "vulkan", diagnostics_);

    // Helpful warning on builds where the validation layer is present but never
    // requested; actual enabling is controlled by the benchmark flag.
    uint32_t version = VK_API_VERSION_1_0;
    if (functions_.vkEnumerateInstanceVersion) {
        functions_.vkEnumerateInstanceVersion(&version);
    }
    log::Write(log::Level::Info, "vulkan",
               "instance API version " + std::to_string(VK_API_VERSION_MAJOR(version)) + "." +
                   std::to_string(VK_API_VERSION_MINOR(version)) + "." +
                   std::to_string(VK_API_VERSION_PATCH(version)));
    return true;
#else
    if (error) *error = "dynamic Vulkan loading is only implemented for Windows in this build";
    return false;
#endif
}

bool Loader::LoadInstanceFunctions(VkInstance instance, std::string* error) {
    instance_ = instance;
    if (!functions_.vkGetInstanceProcAddr) {
        if (error) *error = "vkGetInstanceProcAddr is not loaded";
        return false;
    }
#define VULTRA_LOAD_INSTANCE(name)                                                        \
    functions_.name = reinterpret_cast<PFN_##name>(functions_.vkGetInstanceProcAddr(instance, #name));
    VULTRA_VK_INSTANCE_FUNCTIONS(VULTRA_LOAD_INSTANCE)
#undef VULTRA_LOAD_INSTANCE

    // Debug utils entry points are optional (only present when the extension is enabled).
    if (!functions_.vkDestroyInstance || !functions_.vkEnumeratePhysicalDevices ||
        !functions_.vkCreateDevice) {
        if (error) *error = "required Vulkan instance functions are missing";
        return false;
    }
    return true;
}

bool Loader::LoadDeviceFunctions(VkDevice device, Functions* functions, std::string* error) const {
    if (!functions || !functions_.vkGetDeviceProcAddr) {
        if (error) *error = "vkGetDeviceProcAddr is not available";
        return false;
    }
    const auto get_device_proc_addr =
        reinterpret_cast<PFN_vkGetDeviceProcAddr>(functions_.vkGetDeviceProcAddr);
    *functions = functions_;
#define VULTRA_LOAD_DEVICE(name)                                                          \
    functions->name = reinterpret_cast<PFN_##name>(get_device_proc_addr(device, #name));
    VULTRA_VK_DEVICE_FUNCTIONS(VULTRA_LOAD_DEVICE)
#undef VULTRA_LOAD_DEVICE

    if (!functions->vkDestroyDevice || !functions->vkGetDeviceQueue) {
        if (error) *error = "required Vulkan device functions are missing";
        return false;
    }
    return true;
}

} // namespace vultra::vk
