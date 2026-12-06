#pragma once

#include <windows.h>

#include <filesystem>
#include <string>

namespace vultra::translate::detail {

// Owns a uniquely named temporary directory containing a staged proxy DLL.
// The directory is created exclusively, reparse points are rejected, and
// cleanup checks FreeLibrary/DeleteFileW/RemoveDirectoryW results.
class StagedProxy {
public:
    StagedProxy() = default;
    ~StagedProxy();
    StagedProxy(const StagedProxy&) = delete;
    StagedProxy& operator=(const StagedProxy&) = delete;

    bool Stage(const std::filesystem::path& source, const wchar_t* staged_name,
               std::string* error);
    bool Cleanup(std::string* error);

    HMODULE module() const { return module_; }
    bool loaded() const { return module_ != nullptr; }
    const std::string& source_path() const { return source_path_; }
    const std::string& module_path() const { return module_path_; }

private:
    std::filesystem::path directory_;
    std::filesystem::path staged_;
    HMODULE module_ = nullptr;
    std::string source_path_;
    std::string module_path_;
};

} // namespace vultra::translate::detail
