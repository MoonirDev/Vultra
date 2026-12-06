#include "proxy_staging.hpp"

#include "d3d_common.hpp"

#include <windows.h>

#include <filesystem>
#include <string>

namespace vultra::translate::detail {
namespace {

void AppendError(std::string* error, const char* message) {
    if (error == nullptr) return;
    if (!error->empty()) *error += "; ";
    *error += message;
}

} // namespace

StagedProxy::~StagedProxy() {
    Cleanup(nullptr);
}

bool StagedProxy::Stage(const std::filesystem::path& source, const wchar_t* staged_name,
                        std::string* error) {
    Cleanup(nullptr);
    source_path_ = Narrow(source.wstring());

    std::error_code ec;
    if (!std::filesystem::exists(source, ec) || ec) {
        AppendError(error, "proxy source DLL was not found");
        return false;
    }

    const auto fail = [&](const char* message) {
        AppendError(error, message);
        std::string cleanup_detail;
        if (!Cleanup(&cleanup_detail)) {
            if (error != nullptr) {
                *error += " (cleanup also failed";
                if (!cleanup_detail.empty()) {
                    *error += ": ";
                    *error += cleanup_detail;
                }
                *error += ")";
            }
        }
        return false;
    };

    wchar_t temp_directory[MAX_PATH] = {};
    const DWORD temp_length = GetTempPathW(MAX_PATH, temp_directory);
    if (temp_length == 0 || temp_length >= MAX_PATH) {
        return fail("GetTempPathW failed");
    }

    // GetTempFileNameW creates a unique file atomically. Replace it with a
    // directory of the same name; CreateDirectoryW fails if the name was taken
    // in the meantime, so the staging path cannot be pre-created by another
    // process.
    wchar_t unique_name[MAX_PATH] = {};
    if (GetTempFileNameW(temp_directory, L"vul", 0, unique_name) == 0) {
        return fail("GetTempFileNameW failed");
    }
    if (!DeleteFileW(unique_name)) {
        return fail("failed to remove the temporary seed file");
    }
    if (!CreateDirectoryW(unique_name, nullptr)) {
        return fail("failed to create an exclusive staging directory");
    }
    directory_ = unique_name;

    const DWORD attributes = GetFileAttributesW(directory_.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return fail("staging directory is a reparse point or is inaccessible");
    }

    staged_ = directory_ / staged_name;
    if (!CopyFileW(source.c_str(), staged_.c_str(), FALSE)) {
        return fail("failed to copy the proxy DLL into the staging directory");
    }

    module_ = LoadLibraryExW(
        staged_.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module_ == nullptr) {
        return fail("failed to load the staged proxy DLL");
    }
    module_path_ = ModulePath(module_);
    return true;
}

bool StagedProxy::Cleanup(std::string* error) {
    bool ok = true;
    std::string detail;

    if (module_ != nullptr) {
        if (!FreeLibrary(module_)) {
            ok = false;
            detail += "FreeLibrary failed";
        }
        module_ = nullptr;
    }
    if (!staged_.empty()) {
        if (!DeleteFileW(staged_.c_str())) {
            const DWORD code = GetLastError();
            if (code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND) {
                ok = false;
                if (!detail.empty()) detail += "; ";
                detail += "DeleteFileW failed";
            }
        }
        staged_.clear();
    }
    if (!directory_.empty()) {
        if (!RemoveDirectoryW(directory_.c_str())) {
            const DWORD code = GetLastError();
            if (code != ERROR_PATH_NOT_FOUND) {
                ok = false;
                if (!detail.empty()) detail += "; ";
                detail += "RemoveDirectoryW failed";
            }
        }
        directory_.clear();
    }

    if (!ok && error != nullptr) *error = detail;
    return ok;
}

} // namespace vultra::translate::detail
