#include "vultra/core/json.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/core/version.hpp"
#include "vultra/benchmark/report.hpp"
#include "vultra/translate/dxbc_spirv.hpp"

#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool ReadBinary(const std::filesystem::path& path, std::vector<uint8_t>* data) {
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

bool SamePath(const std::string& left_utf8, const std::string& right_utf8) {
    std::error_code ec;
    const auto left =
        std::filesystem::absolute(vultra::platform::WideFromUtf8(left_utf8), ec)
            .lexically_normal();
    if (ec) return false;
    const auto right =
        std::filesystem::absolute(vultra::platform::WideFromUtf8(right_utf8), ec)
            .lexically_normal();
    if (ec) return false;
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool WriteBinary(const std::filesystem::path& path,
                 const std::vector<uint8_t>& data) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(reinterpret_cast<const char*>(data.data()),
                 static_cast<std::streamsize>(data.size()));
    return output.good();
}

void Usage() {
    std::cout
        << "vultra_dxbc_spirv --input <shader.dxbc> [--profile vs_5_0] "
           "[--timeout-ms 30000] [--output <shader.spv>] [--json <report>]\n"
        << "Translates a captured DXBC shader through an external "
           "vkd3d-compiler/dxbc-spirv backend.\n"
        << "Set VULTRA_DXBC_SPIRV_BACKEND to a backend executable, or put "
           "vkd3d-compiler.exe, dxbc_compiler.exe or dxbc-spirv.exe on PATH.\n"
        << "VULTRA_DXBC_SPIRV_ARGS overrides arguments; placeholders are "
           "{input}, {output}, {profile}. --output and --json must differ.\n";
}

} // namespace

int main(int argc, char** argv) {
    std::string input_path;
    std::string output_path;
    std::string json_path;
    std::string profile;
    uint32_t timeout_ms = 30000;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
            input_path = argv[++i];
        } else if (std::strcmp(argv[i], "--output") == 0 && i + 1 < argc) {
            output_path = argv[++i];
        } else if (std::strcmp(argv[i], "--json") == 0 && i + 1 < argc) {
            json_path = argv[++i];
        } else if (std::strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
            profile = argv[++i];
        } else if (std::strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            char* end = nullptr;
            const unsigned long value =
                std::strtoul(argv[++i], &end, 10);
            if (end == argv[i] || *end != 0 || value < 100 ||
                value > 300000) {
                std::cerr << "invalid --timeout-ms\n";
                return 2;
            }
            timeout_ms = static_cast<uint32_t>(value);
        } else if (std::strcmp(argv[i], "--help") == 0) {
            Usage();
            return 0;
        } else {
            std::cerr << "unknown argument: " << argv[i] << "\n";
            Usage();
            return 2;
        }
    }
    if (input_path.empty()) {
        std::cerr << "--input is required\n";
        Usage();
        return 2;
    }
    for (const auto* other : {&output_path, &json_path}) {
        if (!other->empty() && SamePath(input_path, *other)) {
            std::cerr << "refusing to overwrite the input with an output: "
                      << *other << "\n";
            return 2;
        }
    }
    if (!output_path.empty() && !json_path.empty() &&
        SamePath(output_path, json_path)) {
        std::cerr << "--output and --json must name different files\n";
        return 2;
    }

    const std::filesystem::path input =
        vultra::platform::WideFromUtf8(input_path);
    std::vector<uint8_t> dxbc;
    if (!ReadBinary(input, &dxbc)) {
        std::cerr << "could not read " << input_path << "\n";
        return 2;
    }
    vultra::translate::DxbcSpirvRequest request;
    request.dxbc = std::move(dxbc);
    request.profile = profile;
    request.timeout_ms = timeout_ms;
    const auto result = vultra::translate::TranslateDxbcToSpirv(request);

    vultra::json::Value report;
    report.MakeObject();
    report.Set("schema", 1u);
    report.Set("tool", "vultra_dxbc_spirv");
    report.Set("build", vultra::BuildInfoSummary());
    report.Set("timestamp", vultra::bench::UtcTimestamp());
    report.Set("input", input_path);
    report.Set("profile", profile);
    report.Set("timeout_ms", timeout_ms);
    report.Set("input_bytes", result.input_bytes);
    report.Set("input_checksum", vultra::json::HexU64(result.input_checksum));
    report.Set("backend_path", result.backend_path);
    report.Set("backend_name", result.backend_name);
    report.Set("backend_arguments", result.backend_arguments);
    report.Set("backend_stdout", result.backend_stdout);
    report.Set("backend_stderr", result.backend_stderr);
    report.Set("searched", result.searched);
    report.Set("outcome", result.outcome);
    report.Set("success", result.success);
    report.Set("error", result.error);
    report.Set("output_bytes", result.output_bytes);
    report.Set("output_checksum", vultra::json::HexU64(result.output_checksum));
    report.Set("duration_ms", result.duration_ms);
    std::string output_error;
    if (result.success && !output_path.empty()) {
        if (!WriteBinary(vultra::platform::WideFromUtf8(output_path),
                         result.spirv)) {
            output_error = "could not write " + output_path;
            std::cerr << output_error << "\n";
            report.Set("output_error", output_error);
        } else {
            report.Set("output", output_path);
        }
    }

    const std::string serialized = vultra::json::Serialize(report, true);
    std::cout << serialized << "\n";
    bool json_write_failed = false;
    if (!json_path.empty()) {
        if (!vultra::platform::WriteTextFile(
                vultra::platform::WideFromUtf8(json_path), serialized)) {
            std::cerr << "could not write " << json_path << "\n";
            json_write_failed = true;
        }
    }
    if (json_write_failed) return 3;
    if (result.success) return output_error.empty() ? 0 : 3;
    if (result.outcome == "unsupported-backend" ||
        result.outcome == "invalid-input") {
        return 2;
    }
    return 3;
}
