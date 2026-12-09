#include "vultra/translate/dxbc_spirv.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/platform.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string_view>
#include <utility>
#include <vector>

namespace vultra::translate {
namespace {

namespace fs = std::filesystem;

constexpr const char* kBackendEnv = "VULTRA_DXBC_SPIRV_BACKEND";
constexpr const char* kArgsEnv = "VULTRA_DXBC_SPIRV_ARGS";
constexpr uint32_t kSpirvMagic = 0x07230203u;
constexpr uint32_t kOpExecutionMode = 16u;
constexpr uint32_t kOpCapability = 17u;
constexpr uint32_t kOpDecorate = 71u;
constexpr uint32_t kDecorationDescriptorSet = 34u;
constexpr uint32_t kExecutionModeDenormFlushToZero = 4460u;
constexpr uint32_t kCapabilityDenormFlushToZero = 4465u;

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}

bool ContainsFold(const std::wstring& haystack, const wchar_t* needle) {
    return Lower(haystack).find(Lower(needle)) != std::wstring::npos;
}

std::optional<fs::path> FindOnPath(const std::wstring& name) {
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

std::vector<std::wstring> Tokenize(const std::wstring& text) {
    std::vector<std::wstring> tokens;
    std::wstring current;
    bool quoted = false;
    for (wchar_t ch : text) {
        if (ch == L'"') {
            quoted = !quoted;
            continue;
        }
        if (!quoted && (ch == L' ' || ch == L'\t' || ch == L'\r' ||
                        ch == L'\n')) {
            if (!current.empty()) {
                tokens.push_back(current);
                current.clear();
            }
            continue;
        }
        current.push_back(ch);
    }
    if (!current.empty()) tokens.push_back(current);
    return tokens;
}

void ReplaceAll(std::wstring* text, const std::wstring& from,
                const std::wstring& to) {
    size_t position = 0;
    while ((position = text->find(from, position)) != std::wstring::npos) {
        text->replace(position, from.size(), to);
        position += to.size();
    }
}

std::vector<std::wstring> ExpandArguments(
    const std::vector<std::wstring>& pattern, const std::wstring& input,
    const std::wstring& output, const std::wstring& profile) {
    std::vector<std::wstring> arguments;
    for (std::wstring token : pattern) {
        ReplaceAll(&token, L"{input}", input);
        ReplaceAll(&token, L"{output}", output);
        ReplaceAll(&token, L"{profile}", profile);
        if (!token.empty()) arguments.push_back(std::move(token));
    }
    return arguments;
}

bool ReadBinary(const fs::path& path, std::vector<uint8_t>* data) {
    if (data == nullptr) return false;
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

bool WriteBinary(const fs::path& path, const std::vector<uint8_t>& data) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(reinterpret_cast<const char*>(data.data()),
                 static_cast<std::streamsize>(data.size()));
    return output.good();
}

bool IsDxbc(const std::vector<uint8_t>& data) {
    return data.size() >= 8 && data[0] == 'D' && data[1] == 'X' &&
           data[2] == 'B' && data[3] == 'C';
}

bool ValidateSpirv(const std::vector<uint8_t>& data, std::string* error) {
    if (data.size() < 5 * sizeof(uint32_t)) {
        *error = "backend output is shorter than a SPIR-V header";
        return false;
    }
    if (data.size() % sizeof(uint32_t) != 0) {
        *error = "backend output size is not a multiple of four bytes";
        return false;
    }
    uint32_t words[5] = {};
    std::memcpy(words, data.data(), sizeof(words));
    if (words[0] != kSpirvMagic) {
        *error = "backend output does not start with the SPIR-V magic";
        return false;
    }
    if (words[1] == 0) {
        *error = "backend output has a zero SPIR-V version";
        return false;
    }
    if (words[3] == 0) {
        *error = "backend output has a zero SPIR-V bound";
        return false;
    }
    if (words[4] != 0) {
        *error = "backend output has a nonzero SPIR-V schema";
        return false;
    }
    return true;
}

std::wstring JoinArguments(const std::vector<std::wstring>& arguments) {
    std::wstring text;
    for (const auto& argument : arguments) {
        if (!text.empty()) text.push_back(L' ');
        text += platform::QuoteArg(argument);
    }
    return text;
}

std::string SearchedText() {
    return "set VULTRA_DXBC_SPIRV_BACKEND to vkd3d-compiler/dxbc_compiler/"
           "dxbc-spirv, or put vkd3d-compiler.exe, dxbc_compiler.exe or "
           "dxbc-spirv.exe on PATH";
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

} // namespace

std::string DxbcSpirvBackendSearch() {
    ::std::string text = SearchedText();
    const auto configured = platform::GetEnv(kBackendEnv);
    if (configured && !configured->empty()) {
        text += "; configured backend: " + *configured;
    }
    return text;
}

bool RemapDescriptorSet(std::vector<uint8_t>* spirv, uint32_t from, uint32_t to,
                        bool* changed) {
    if (changed) *changed = false;
    if (spirv == nullptr) return false;
    if (from == to) return true;
    if (spirv->size() < 5 * sizeof(uint32_t) ||
        spirv->size() % sizeof(uint32_t) != 0) {
        return false;
    }
    const size_t word_count = spirv->size() / sizeof(uint32_t);
    std::vector<uint32_t> words(word_count);
    std::memcpy(words.data(), spirv->data(), spirv->size());
    if (words[0] != kSpirvMagic) return false;

    std::vector<size_t> matches;
    for (size_t i = 5; i < words.size();) {
        const uint32_t instruction = words[i];
        const uint32_t count = instruction >> 16;
        if (count == 0 || i + count > words.size()) return false;
        if ((instruction & 0xFFFFu) == kOpDecorate && count >= 4 &&
            words[i + 2] == kDecorationDescriptorSet &&
            words[i + 3] == from) {
            matches.push_back(i + 3);
        }
        i += count;
    }
    if (matches.empty()) return true;
    for (const size_t index : matches) words[index] = to;
    std::memcpy(spirv->data(), words.data(), words.size() * sizeof(uint32_t));
    if (changed) *changed = true;
    return true;
}

bool StripDenormFlushToZero32(std::vector<uint8_t>* spirv, bool* changed) {
    if (changed) *changed = false;
    if (spirv == nullptr || spirv->size() < 5 * sizeof(uint32_t) ||
        spirv->size() % sizeof(uint32_t) != 0) {
        return false;
    }
    const size_t word_count = spirv->size() / sizeof(uint32_t);
    std::vector<uint32_t> words(word_count);
    std::memcpy(words.data(), spirv->data(), spirv->size());
    if (words[0] != kSpirvMagic) return false;

    std::vector<uint32_t> output;
    output.reserve(words.size());
    output.insert(output.end(), words.begin(), words.begin() + 5);

    bool removed_capability = false;
    bool removed_mode = false;
    bool other_flush_mode = false;
    for (size_t i = 5; i < words.size();) {
        const uint32_t instruction = words[i];
        const uint32_t count = instruction >> 16;
        const uint32_t opcode = instruction & 0xFFFFu;
        if (count == 0 || i + count > words.size()) return false;

        if (opcode == kOpCapability && count >= 2 &&
            words[i + 1] == kCapabilityDenormFlushToZero) {
            removed_capability = true;
            i += count;
            continue;
        }
        if (opcode == kOpExecutionMode && count >= 4 &&
            words[i + 2] == kExecutionModeDenormFlushToZero) {
            if (words[i + 3] == 32) {
                removed_mode = true;
                i += count;
                continue;
            }
            other_flush_mode = true;
        }
        output.insert(output.end(), words.begin() + i,
                      words.begin() + i + count);
        i += count;
    }

    if (!removed_mode) return true;
    if (removed_capability && other_flush_mode) {
        // Capabilities must precede the rest of the instruction stream.
        output.insert(output.begin() + 5,
                      (2u << 16) | kOpCapability);
        output.insert(output.begin() + 6, kCapabilityDenormFlushToZero);
    }

    std::vector<uint8_t> bytes(output.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), output.data(), bytes.size());
    *spirv = std::move(bytes);
    if (changed) *changed = true;
    return true;
}

DxbcSpirvResult TranslateDxbcToSpirv(const DxbcSpirvRequest& request) {
    DxbcSpirvResult result;
    result.input_bytes = static_cast<uint32_t>(request.dxbc.size());
    result.input_checksum =
        checksum::Fnv1a64(request.dxbc.data(), request.dxbc.size());
    result.searched = SearchedText();
    if (!IsDxbc(request.dxbc)) {
        result.outcome = "invalid-input";
        result.error = "input is not a DXBC container";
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
        const wchar_t* const candidates[] = {L"vkd3d-compiler.exe",
                                             L"vkd3d-compiler",
                                             L"dxbc_compiler.exe",
                                             L"dxbc_compiler",
                                             L"dxbc-spirv.exe",
                                             L"dxbc-spirv"};
        for (const wchar_t* name : candidates) {
            const auto found = FindOnPath(name);
            if (found) {
                backend = *found;
                break;
            }
        }
        if (backend.empty()) {
            result.outcome = "unsupported-backend";
            result.error = "no DXBC-to-SPIR-V backend is installed";
            return result;
        }
    }
    result.backend_path = platform::Utf8FromWide(backend.wstring());
    const std::wstring backend_name = backend.filename().wstring();
    result.backend_name = platform::Utf8FromWide(backend_name);

    std::vector<std::wstring> pattern;
    const auto configured_args = platform::GetEnv(kArgsEnv);
    if (configured_args && !configured_args->empty()) {
        pattern = Tokenize(platform::WideFromUtf8(*configured_args));
    } else if (ContainsFold(backend_name, L"vkd3d-compiler")) {
        // vkd3d 2.1/2.2 target name: spirv-binary.
        pattern = {L"-b", L"spirv-binary", L"-o", L"{output}", L"{input}"};
    } else {
        // doitsujin/dxbc-spirv: dxbc_compiler <input> --spv <output>.
        pattern = {L"{input}", L"--spv", L"{output}"};
    }

    std::error_code ec;
    const fs::path directory =
        fs::temp_directory_path(ec) / "Vultra" / "dxbc-spirv";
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
    static std::atomic<uint64_t> sequence{0};
    TempPair files;
    std::random_device random;
    for (uint32_t attempt = 0; attempt < 16 && files.directory.empty();
         ++attempt) {
        const uint64_t id =
            static_cast<uint64_t>(std::chrono::steady_clock::now()
                                      .time_since_epoch()
                                      .count()) +
            sequence.fetch_add(1) +
            (static_cast<uint64_t>(random()) << 32) + random();
        const fs::path candidate =
            directory / ("run-" + std::to_string(id));
        ec.clear();
        if (fs::create_directory(candidate, ec)) {
            files.directory = candidate;
        }
    }
    if (files.directory.empty()) {
        result.outcome = "backend-launch-failed";
        result.error = "could not create a unique temporary directory";
        return result;
    }
    files.input = files.directory / "shader.dxbc";
    files.output = files.directory / "shader.spv";
    if (!WriteBinary(files.input, request.dxbc)) {
        result.outcome = "backend-launch-failed";
        result.error = "could not write the temporary DXBC input";
        return result;
    }

    const std::wstring input_wide = files.input.wstring();
    const std::wstring output_wide = files.output.wstring();
    const auto arguments = ExpandArguments(
        pattern, input_wide, output_wide, platform::WideFromUtf8(request.profile));
    result.backend_arguments =
        platform::Utf8FromWide(JoinArguments(arguments));
    const uint32_t timeout_ms =
        request.timeout_ms < 100 ? 100 : request.timeout_ms;
    const auto process = platform::RunProcess(
        backend, arguments, timeout_ms, backend.parent_path());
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
    result.output_checksum =
        checksum::Fnv1a64(spirv.data(), spirv.size());
    result.spirv = std::move(spirv);
    result.outcome = "translated";
    result.success = true;
    return result;
}

} // namespace vultra::translate
