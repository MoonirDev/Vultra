#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace vultra::translate {

// Validated inventory of the DXBC files written by the staged d3d11 proxy.
// `complete` is false when the manifest is missing/empty, an entry is malformed,
// a file is missing or has the wrong size/hash, or the proxy reported a write
// error or the 4096-call cap.
struct ShaderInventory {
    bool manifest_found = false;
    bool complete = false;
    uint32_t entries = 0;
    uint32_t vs = 0;
    uint32_t ps = 0;
    uint32_t cs = 0;
    uint32_t gs = 0;
    uint32_t hs = 0;
    uint32_t ds = 0;
    uint64_t bytes = 0;
    uint64_t distinct_bytes = 0;
    uint32_t distinct_hashes = 0;
    uint64_t checksum = 0;
    uint32_t invalid_entries = 0;
    std::string error;
};

namespace shader_manifest_detail {

inline std::string TokenValue(const std::string& token, const char* prefix) {
    const size_t length = std::char_traits<char>::length(prefix);
    if (token.size() <= length || token.compare(0, length, prefix) != 0) return {};
    return token.substr(length);
}

inline bool ParseU64(const std::string& text, int base, uint64_t* value) {
    if (text.empty()) return false;
    const char* begin = text.data();
    const char* end = text.data() + text.size();
    const auto parsed = std::from_chars(begin, end, *value, base);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

inline bool ParseHash(std::string text, uint64_t* value) {
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        text.erase(0, 2);
    }
    return ParseU64(text, 16, value);
}

inline uint64_t Fnv1a64(const uint8_t* bytes, size_t size) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

inline uint64_t InventoryChecksum(const std::map<uint64_t, uint64_t>& unique) {
    uint64_t checksum = 14695981039346656037ull;
    for (const auto& [hash, size] : unique) {
        (void)size;
        for (int shift = 0; shift < 64; shift += 8) {
            checksum ^= (hash >> shift) & 0xff;
            checksum *= 1099511628211ull;
        }
    }
    return checksum;
}

} // namespace shader_manifest_detail

inline ShaderInventory ReadShaderInventory(const std::filesystem::path& directory) {
    using namespace shader_manifest_detail;
    ShaderInventory result;

    std::error_code ec;
    const auto manifest_path = directory / L"manifest.txt";
    result.manifest_found = std::filesystem::exists(manifest_path, ec);
    if (!result.manifest_found) {
        result.error = "shader manifest was not created";
        return result;
    }
    if (std::filesystem::exists(directory / L"capture_error.txt", ec)) {
        result.error = "shader capture reported a write error";
    } else if (std::filesystem::exists(directory / L"capture_truncated.txt", ec)) {
        result.error = "shader capture reached the 4096-call cap";
    }

    std::ifstream manifest(manifest_path);
    if (!manifest) {
        if (result.error.empty()) result.error = "shader manifest could not be opened";
        return result;
    }

    std::map<uint64_t, uint64_t> unique;
    std::string line;
    while (std::getline(manifest, line)) {
        std::istringstream tokens(line);
        std::string token;
        std::string stage;
        std::string file;
        uint64_t size = 0;
        uint64_t hash = 0;
        bool have_size = false;
        bool have_hash = false;
        while (tokens >> token) {
            if (const auto stage_value = TokenValue(token, "stage="); !stage_value.empty()) {
                stage = stage_value;
            } else if (const auto file_value = TokenValue(token, "file="); !file_value.empty()) {
                file = file_value;
            } else if (const auto size_value = TokenValue(token, "size="); !size_value.empty()) {
                have_size = ParseU64(size_value, 10, &size);
            } else if (const auto hash_value = TokenValue(token, "hash="); !hash_value.empty()) {
                have_hash = ParseHash(hash_value, &hash);
            }
        }

        const bool known_stage = stage == "vs" || stage == "ps" || stage == "cs" ||
                                 stage == "gs" || stage == "hs" || stage == "ds";
        const bool safe_file = !file.empty() && file != "." && file != ".." &&
                               file.find('\\') == std::string::npos &&
                               file.find('/') == std::string::npos &&
                               file.find(':') == std::string::npos;
        bool valid = known_stage && safe_file && have_size && have_hash && size > 0 &&
                     size <= 64ull * 1024 * 1024 && hash != 0;
        uint64_t actual_hash = 0;
        if (valid) {
            const auto shader_path = directory / std::filesystem::path(file);
            const auto actual_size = std::filesystem::file_size(shader_path, ec);
            if (ec || actual_size != size) {
                valid = false;
                ec.clear();
            } else {
                std::ifstream shader(shader_path, std::ios::binary);
                std::vector<uint8_t> bytes(static_cast<size_t>(size));
                shader.read(reinterpret_cast<char*>(bytes.data()),
                            static_cast<std::streamsize>(bytes.size()));
                if (!shader || static_cast<uint64_t>(shader.gcount()) != size) {
                    valid = false;
                } else {
                    actual_hash = Fnv1a64(bytes.data(), bytes.size());
                    if (actual_hash != hash) valid = false;
                }
            }
        }
        if (!valid) {
            ++result.invalid_entries;
            continue;
        }

        ++result.entries;
        result.bytes += size;
        if (stage == "vs") ++result.vs;
        else if (stage == "ps") ++result.ps;
        else if (stage == "cs") ++result.cs;
        else if (stage == "gs") ++result.gs;
        else if (stage == "hs") ++result.hs;
        else if (stage == "ds") ++result.ds;

        const auto [it, inserted] = unique.emplace(actual_hash, size);
        if (!inserted && it->second != size) {
            result.invalid_entries++;
            result.error = "duplicate shader hash has inconsistent sizes";
        }
    }

    if (result.entries == 0 && result.error.empty()) {
        result.error = "shader manifest contained no valid entries";
    }
    if (result.invalid_entries != 0 && result.error.empty()) {
        result.error = "shader manifest contained invalid entries";
    }
    result.distinct_hashes = static_cast<uint32_t>(unique.size());
    for (const auto& [hash, size] : unique) {
        (void)hash;
        result.distinct_bytes += size;
    }
    result.checksum = InventoryChecksum(unique);
    result.complete = result.manifest_found && result.entries > 0 &&
                      result.invalid_entries == 0 && result.error.empty();
    return result;
}

} // namespace vultra::translate
