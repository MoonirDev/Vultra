#include "vultra/translate/glsl_spirv.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/platform.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string_view>
#include <vector>

namespace vultra::translate {
namespace {

namespace fs = std::filesystem;

constexpr const char* kBackendEnv = "VULTRA_GLSL_SPIRV_BACKEND";
constexpr uint32_t kSpirvMagic = 0x07230203u;

std::optional<fs::path> FindOnPath(const wchar_t* name) {
    const auto path_text = platform::GetEnv("PATH");
    if (!path_text || path_text->empty()) return std::nullopt;
    const std::wstring path = platform::WideFromUtf8(*path_text);
    size_t start = 0;
    while (start <= path.size()) {
        const size_t end = path.find(L';', start);
        std::wstring entry = path.substr(
            start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (!entry.empty() && entry.front() == L'"' && entry.back() == L'"') {
            entry = entry.substr(1, entry.size() - 2);
        }
        if (!entry.empty()) {
            const fs::path candidate = fs::path(entry) / name;
            if (platform::FileExists(candidate)) return candidate;
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return std::nullopt;
}

std::string SearchedText() {
    std::string text = "VULTRA_GLSL_SPIRV_BACKEND or PATH glslc.exe";
    const auto configured = platform::GetEnv(kBackendEnv);
    if (configured && !configured->empty()) {
        text += "; configured backend: " + *configured;
    }
    return text;
}

bool ValidateSpirv(const std::vector<uint8_t>& data, std::string* error) {
    if (data.size() < 5 * sizeof(uint32_t)) {
        *error = "SPIR-V output is shorter than a header";
        return false;
    }
    if (data.size() % sizeof(uint32_t) != 0) {
        *error = "SPIR-V output is not word aligned";
        return false;
    }
    uint32_t header[5] = {};
    std::memcpy(header, data.data(), sizeof(header));
    if (header[0] != kSpirvMagic) {
        *error = "SPIR-V magic is invalid";
        return false;
    }
    if (header[3] == 0) {
        *error = "SPIR-V bound is zero";
        return false;
    }
    if (header[4] != 0) {
        *error = "SPIR-V schema is nonzero";
        return false;
    }
    return true;
}

struct TempPair {
    fs::path directory;
    fs::path input;
    fs::path output;
    ~TempPair() {
        std::error_code ec;
        if (!directory.empty()) fs::remove_all(directory, ec);
    }
};

bool WriteText(const fs::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return out.good();
}

bool ReadBinary(const fs::path& path, std::vector<uint8_t>* data) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;
    const auto size = input.tellg();
    if (size <= 0) return false;
    input.seekg(0, std::ios::beg);
    data->resize(static_cast<size_t>(size));
    input.read(reinterpret_cast<char*>(data->data()),
               static_cast<std::streamsize>(data->size()));
    return input.good() || input.eof();
}

} // namespace

std::string GlslSpirvBackendSearch() { return SearchedText(); }

GlslSpirvResult TranslateGlslToSpirv(const GlslSpirvRequest& request) {
    GlslSpirvResult result;
    result.input_bytes = static_cast<uint32_t>(request.source.size());
    result.input_checksum = checksum::Fnv1a64(request.source.data(),
                                             request.source.size());
    result.searched = SearchedText();
    if (request.source.empty()) {
        result.outcome = "invalid-input";
        result.error = "GLSL source is empty";
        return result;
    }

    fs::path backend;
    const auto configured = platform::GetEnv(kBackendEnv);
    if (configured && !configured->empty()) {
        const fs::path candidate = platform::WideFromUtf8(*configured);
        if (!platform::FileExists(candidate)) {
            result.outcome = "unsupported-backend";
            result.error = "configured backend does not exist: " + *configured;
            return result;
        }
        backend = candidate;
    } else {
        const auto found = FindOnPath(L"glslc.exe");
        if (!found) {
            result.outcome = "unsupported-backend";
            result.error = "no GLSL-to-SPIR-V backend is installed";
            return result;
        }
        backend = *found;
    }
    result.backend_path = platform::Utf8FromWide(backend.wstring());
    result.backend_name = platform::Utf8FromWide(backend.filename().wstring());

    std::error_code ec;
    const fs::path directory =
        fs::temp_directory_path(ec) / "Vultra" / "glsl-spirv";
    if (ec) {
        result.outcome = "backend-launch-failed";
        result.error = "could not resolve the temporary directory";
        return result;
    }
    fs::create_directories(directory, ec);
    if (ec) {
        result.outcome = "backend-launch-failed";
        result.error = "could not create the temporary directory";
        return result;
    }
    TempPair files;
    for (uint32_t attempt = 0; attempt < 16 && files.directory.empty();
         ++attempt) {
        const fs::path candidate =
            directory /
            ("run-" + std::to_string(static_cast<uint64_t>(
                         std::chrono::steady_clock::now().time_since_epoch().count()) +
                     attempt));
        ec.clear();
        if (fs::create_directory(candidate, ec)) files.directory = candidate;
    }
    if (files.directory.empty()) {
        result.outcome = "backend-launch-failed";
        result.error = "could not create a unique temporary directory";
        return result;
    }
    files.input = files.directory / (request.pixel_stage ? "shader.frag" : "shader.vert");
    files.output = files.directory / "shader.spv";
    if (!WriteText(files.input, request.source)) {
        result.outcome = "backend-launch-failed";
        result.error = "could not write the temporary GLSL input";
        return result;
    }

    std::vector<std::wstring> arguments = {
        L"-fshader-stage=" + std::wstring(request.pixel_stage ? L"fragment"
                                                              : L"vertex"),
        files.input.wstring(),
        L"-o",
        files.output.wstring()};
    std::wstring joined;
    for (const auto& argument : arguments) {
        if (!joined.empty()) joined += L' ';
        joined += argument;
    }
    result.backend_arguments = platform::Utf8FromWide(joined);
    const uint32_t timeout_ms =
        request.timeout_ms < 100 ? 100 : request.timeout_ms;
    const auto process = platform::RunProcess(backend, arguments, timeout_ms,
                                              backend.parent_path());
    result.duration_ms = process.duration_ms;
    result.backend_stdout = process.stdout_text;
    result.backend_stderr = process.stderr_text;
    if (!process.launched) {
        result.outcome = "backend-launch-failed";
        result.error = "backend process could not be launched";
        return result;
    }
    if (process.timed_out) {
        result.outcome = "backend-timeout";
        result.error = "backend exceeded the " + std::to_string(timeout_ms) +
                       " ms timeout";
        return result;
    }
    if (process.exit_code != 0) {
        result.outcome = "backend-failed";
        result.error = "backend exited with code " +
                       std::to_string(process.exit_code);
        if (!process.stderr_text.empty()) {
            result.error += ": " + process.stderr_text.substr(
                                       0, (std::min)(
                                              process.stderr_text.size(),
                                              static_cast<size_t>(200)));
        }
        return result;
    }

    std::vector<uint8_t> spirv;
    if (!ReadBinary(files.output, &spirv)) {
        result.outcome = "invalid-output";
        result.error = "backend produced no SPIR-V output file";
        return result;
    }
    std::string validation_error;
    if (!ValidateSpirv(spirv, &validation_error)) {
        result.outcome = "invalid-output";
        result.error = validation_error;
        return result;
    }
    result.output_bytes = static_cast<uint32_t>(spirv.size());
    result.output_checksum = checksum::Fnv1a64(spirv.data(), spirv.size());
    result.spirv = std::move(spirv);
    result.outcome = "translated";
    result.success = true;
    return result;
}

} // namespace vultra::translate
