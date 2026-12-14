#include "vultra/translate/dxbc_spirv.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/platform.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <random>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vultra::translate {
namespace {

namespace fs = std::filesystem;

constexpr const char* kBackendEnv = "VULTRA_DXBC_SPIRV_BACKEND";
constexpr const char* kArgsEnv = "VULTRA_DXBC_SPIRV_ARGS";
constexpr uint32_t kSpirvMagic = 0x07230203u;
constexpr uint32_t kOpName = 5u;
constexpr uint32_t kOpExecutionMode = 16u;
constexpr uint32_t kOpCapability = 17u;
constexpr uint32_t kOpTypeInt = 21u;
constexpr uint32_t kOpTypeBool = 20u;
constexpr uint32_t kOpTypeFloat = 22u;
constexpr uint32_t kOpTypeVector = 23u;
constexpr uint32_t kOpTypeMatrix = 24u;
constexpr uint32_t kOpTypeImage = 25u;
constexpr uint32_t kOpTypeSampler = 26u;
constexpr uint32_t kOpTypeSampledImage = 27u;
constexpr uint32_t kOpTypeArray = 28u;
constexpr uint32_t kOpTypeStruct = 30u;
constexpr uint32_t kOpTypePointer = 32u;
constexpr uint32_t kOpConstant = 43u;
constexpr uint32_t kOpVariable = 59u;
constexpr uint32_t kOpDecorate = 71u;
constexpr uint32_t kOpMemberDecorate = 72u;
constexpr uint32_t kDecorationBlock = 2u;
constexpr uint32_t kDecorationBuiltIn = 11u;
constexpr uint32_t kDecorationLocation = 30u;
constexpr uint32_t kDecorationBinding = 33u;
constexpr uint32_t kDecorationDescriptorSet = 34u;
constexpr uint32_t kDecorationOffset = 35u;
constexpr uint32_t kExecutionModeDenormFlushToZero = 4460u;
constexpr uint32_t kCapabilityDenormFlushToZero = 4465u;
constexpr uint32_t kStorageClassUniformConstant = 0u;
constexpr uint32_t kStorageClassInput = 1u;
constexpr uint32_t kStorageClassUniform = 2u;
constexpr uint32_t kExternalPixelSet = 1u;
constexpr uint32_t kExternalPixelUniformBinding = 0u;
constexpr uint32_t kExternalPixelSamplerBinding = 4u;
constexpr uint32_t kExternalPixelImageBinding = 12u;
constexpr uint32_t kExternalPixelCombinedBinding = 20u;
constexpr uint32_t kExternalPixelUavBinding = 28u;

// Process-wide cache of translated shader modules. The backend is an external
// process, so translating the same DXBC once per draw dominates replay time.
struct TranslatedShaderCache {
    std::mutex mutex;
    std::unordered_map<std::string, DxbcSpirvResult> entries;
};

TranslatedShaderCache& TranslationCache() {
    static TranslatedShaderCache cache;
    return cache;
}

bool TranslationCacheEnabled() {
    const auto value = platform::GetEnv("VULTRA_DXBC_SPIRV_CACHE");
    return !value || *value != "0";
}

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

namespace {

std::string ReadSpirvString(const std::vector<uint32_t>& words, size_t start,
                            size_t end) {
    std::string text;
    for (size_t i = start; i < end; ++i) {
        const uint32_t word = words[i];
        for (int byte = 0; byte < 4; ++byte) {
            const char ch = static_cast<char>((word >> (byte * 8)) & 0xFFu);
            if (ch == '\0') return text;
            text.push_back(ch);
        }
    }
    return text;
}

bool ParseRegisterName(const std::string& name, const char* prefix,
                       uint32_t* index) {
    const size_t prefix_length = std::strlen(prefix);
    if (name.size() <= prefix_length ||
        name.compare(0, prefix_length, prefix) != 0) {
        return false;
    }
    uint32_t value = 0;
    for (size_t i = prefix_length; i < name.size(); ++i) {
        if (name[i] < '0' || name[i] > '9') return false;
        value = value * 10 + static_cast<uint32_t>(name[i] - '0');
        if (value > 99) return false;
    }
    *index = value;
    return true;
}

struct ExternalResource {
    size_t set_position = 0;
    size_t binding_position = 0;
    uint32_t kind = 0;  // 0 uniform, 1 sampler, 2 image
    uint32_t reg = 0;
    uint32_t canonical_binding = 0;
};

bool ParseExternalStageBindings(
    const std::vector<uint32_t>& words, bool pixel_stage,
    std::vector<ExternalResource>* resources,
    ExternalStageBindingCounts* counts, std::string* error) {
    std::unordered_map<uint32_t, std::string> names;
    std::unordered_map<uint32_t, uint32_t> variable_types;
    std::unordered_map<uint32_t, uint32_t> variable_storage;
    std::unordered_map<uint32_t, uint32_t> pointer_pointee;
    std::unordered_map<uint32_t, uint32_t> type_opcodes;
    std::unordered_map<uint32_t, uint32_t> type_sizes;
    std::unordered_map<uint32_t, uint32_t> constant_values;
    std::unordered_map<uint32_t, std::vector<uint32_t>> struct_members;
    std::unordered_map<uint32_t, uint32_t> image_sampled;
    std::unordered_map<uint32_t, uint32_t> image_dim;
    std::unordered_map<uint32_t, uint32_t> image_arrayed;
    std::unordered_map<uint32_t, uint32_t> image_ms;
    std::unordered_map<uint32_t, bool> block_types;
    std::unordered_map<uint32_t, std::unordered_map<uint32_t, uint32_t>>
        member_offsets;
    std::unordered_map<uint32_t, uint32_t> set_values;
    std::unordered_map<uint32_t, uint32_t> binding_values;
    std::unordered_map<uint32_t, size_t> set_positions;
    std::unordered_map<uint32_t, size_t> binding_positions;

    for (size_t i = 5; i < words.size();) {
        const uint32_t instruction = words[i];
        const uint32_t count = instruction >> 16;
        const uint32_t opcode = instruction & 0xFFFFu;
        if (count == 0 || i + count > words.size()) {
            if (error) *error = "malformed SPIR-V instruction stream";
            return false;
        }
        if (opcode == kOpName && count >= 3) {
            names[words[i + 1]] = ReadSpirvString(words, i + 2, i + count);
        } else if (opcode == kOpTypePointer && count >= 4) {
            pointer_pointee[words[i + 1]] = words[i + 3];
            type_opcodes[words[i + 1]] = opcode;
        } else if (opcode == kOpTypeImage) {
            if (count < 9) {
                if (error) *error = "malformed OpTypeImage";
                return false;
            }
            type_opcodes[words[i + 1]] = opcode;
            image_sampled[words[i + 1]] = words[i + 7];
            image_dim[words[i + 1]] = words[i + 3];
            image_arrayed[words[i + 1]] = words[i + 5];
            image_ms[words[i + 1]] = words[i + 6];
        } else if (opcode == kOpTypeInt && count >= 4) {
            type_sizes[words[i + 1]] = words[i + 2] / 8;
        } else if (opcode == kOpTypeBool && count >= 2) {
            // Booleans take no space in a uniform block layout.
            type_sizes[words[i + 1]] = 0;
        } else if (opcode == kOpTypeFloat && count >= 3) {
            type_sizes[words[i + 1]] = words[i + 2] / 8;
        } else if (opcode == kOpTypeVector && count >= 4) {
            const auto component = type_sizes.find(words[i + 2]);
            if (component == type_sizes.end()) {
                if (error) *error = "vector component type is unknown";
                return false;
            }
            type_sizes[words[i + 1]] = component->second * words[i + 3];
        } else if (opcode == kOpTypeMatrix && count >= 4) {
            const auto column = type_sizes.find(words[i + 2]);
            if (column == type_sizes.end()) {
                if (error) *error = "matrix column type is unknown";
                return false;
            }
            type_sizes[words[i + 1]] = column->second * words[i + 3];
        } else if (opcode == kOpTypeArray && count >= 4) {
            const auto element = type_sizes.find(words[i + 2]);
            const auto length = constant_values.find(words[i + 3]);
            if (element == type_sizes.end() || length == constant_values.end()) {
                if (error) *error = "array element type or length is unknown";
                return false;
            }
            type_sizes[words[i + 1]] = element->second * length->second;
        } else if (opcode == kOpConstant && count >= 4) {
            constant_values[words[i + 2]] = words[i + 3];
        } else if (opcode == kOpTypeStruct) {
            if (count < 2) {
                if (error) *error = "malformed OpTypeStruct";
                return false;
            }
            type_opcodes[words[i + 1]] = opcode;
            struct_members[words[i + 1]].assign(words.begin() + i + 2,
                                                words.begin() + i + count);
        } else if (opcode == kOpTypeSampler || opcode == kOpTypeSampledImage) {
            if (count < 2) {
                if (error) *error = "malformed resource type";
                return false;
            }
            type_opcodes[words[i + 1]] = opcode;
        } else if (opcode == kOpVariable && count >= 4) {
            variable_types[words[i + 2]] = words[i + 1];
            variable_storage[words[i + 2]] = words[i + 3];
        } else if (opcode == kOpDecorate && count >= 3) {
            const uint32_t id = words[i + 1];
            const uint32_t decoration = words[i + 2];
            if (decoration == kDecorationBlock) {
                block_types[id] = true;
            } else if (count >= 4 && decoration == kDecorationDescriptorSet) {
                if (!set_positions.emplace(id, i + 3).second) {
                    if (error) *error = "duplicate DescriptorSet decoration";
                    return false;
                }
                set_values[id] = words[i + 3];
            } else if (count >= 4 && decoration == kDecorationBinding) {
                if (!binding_positions.emplace(id, i + 3).second) {
                    if (error) *error = "duplicate Binding decoration";
                    return false;
                }
                binding_values[id] = words[i + 3];
            }
        } else if (opcode == kOpMemberDecorate && count >= 5 &&
                   words[i + 3] == kDecorationOffset) {
            member_offsets[words[i + 1]][words[i + 2]] = words[i + 4];
        }
        i += count;
    }

    // Descriptor decorations on anything other than a variable are not
    // replayable; fail closed instead of leaving a resource at set 0.
    for (const auto& [id, position] : set_positions) {
        (void)position;
        if (variable_types.find(id) == variable_types.end()) {
            if (error) *error = "DescriptorSet decoration on a non-variable";
            return false;
        }
    }
    for (const auto& [id, position] : binding_positions) {
        (void)position;
        if (variable_types.find(id) == variable_types.end()) {
            if (error) *error = "Binding decoration on a non-variable";
            return false;
        }
    }

    uint32_t uniform_mask = 0;
    uint32_t sampler_mask = 0;
    uint32_t image_mask = 0;
    uint32_t combined_mask = 0;
    uint32_t uav_mask = 0;
    for (const auto& [id, type] : variable_types) {
        const auto set_it = set_values.find(id);
        const auto binding_it = binding_values.find(id);
        if (set_it == set_values.end() && binding_it == binding_values.end()) {
            continue;
        }
        // Resource variables must carry both decorations; the translator
        // emits them as a pair and a partial pair is not replayable.
        if (set_it == set_values.end() || binding_it == binding_values.end()) {
            if (error) *error = "resource has a partial set/binding pair";
            return false;
        }
        if (set_it->second > kExternalPixelSet) {
            if (error) *error = "resource uses a descriptor set above 1";
            return false;
        }
        const auto pointer = pointer_pointee.find(type);
        if (pointer == pointer_pointee.end()) {
            if (error) *error = "resource variable is not a pointer";
            return false;
        }
        const auto pointee = type_opcodes.find(pointer->second);
        if (pointee == type_opcodes.end()) {
            if (error) *error = "resource pointee type is unknown";
            return false;
        }
        const auto name = names.find(id);
        if (name == names.end()) {
            if (error) *error = "resource variable has no OpName";
            return false;
        }
        const auto storage = variable_storage.find(id);
        if (storage == variable_storage.end()) {
            if (error) *error = "resource variable has no storage class";
            return false;
        }

        ExternalResource resource;
        resource.set_position = set_positions.at(id);
        resource.binding_position = binding_positions.at(id);
        switch (pointee->second) {
        case kOpTypeStruct: {
            if (storage->second != kStorageClassUniform) {
                if (error) *error = "uniform resource is not in Uniform storage";
                return false;
            }
            if (block_types.find(pointer->second) == block_types.end()) {
                if (error) *error = "uniform struct is not Block-decorated";
                return false;
            }
            uint32_t reg = 0;
            if (!ParseRegisterName(name->second, "cb", &reg)) {
                // glslang names the block instance `_` by default; the block
                // type keeps the cbN name, so fall back to it.
                const auto type_name = names.find(pointer->second);
                if (type_name == names.end() ||
                    !ParseRegisterName(type_name->second, "cb", &reg)) {
                    if (error) *error = "uniform variable name is not cbN";
                    return false;
                }
            }
            if (reg > 3) {
                if (error) *error = "uniform register exceeds cb3";
                return false;
            }
            if (pixel_stage && reg > 3) {
                if (error) *error = "PS constant register exceeds cb3";
                return false;
            }
            const uint32_t bit = 1u << reg;
            if ((uniform_mask & bit) != 0) {
                if (error) *error = "duplicate uniform register";
                return false;
            }
            uniform_mask |= bit;
            resource.kind = 0;
            resource.reg = reg;
            resource.canonical_binding = reg;
            ++counts->uniform_buffers;
            const auto members = struct_members.find(pointer->second);
            const auto offsets = member_offsets.find(pointer->second);
            if (members == struct_members.end() ||
                offsets == member_offsets.end() ||
                members->second.size() != offsets->second.size()) {
                if (error) *error = "uniform block layout is incomplete";
                return false;
            }
            uint32_t required = 0;
            for (size_t member = 0; member < members->second.size(); ++member) {
                const auto size = type_sizes.find(members->second[member]);
                const auto offset =
                    offsets->second.find(static_cast<uint32_t>(member));
                if (size == type_sizes.end() ||
                    offset == offsets->second.end()) {
                    if (error) {
                        *error = "uniform block member layout is unsupported";
                    }
                    return false;
                }
                required = (std::max)(required, offset->second + size->second);
            }
            if (required == 0) required = 16;
            if (required > counts->required_uniform_bytes[reg]) {
                counts->required_uniform_bytes[reg] = required;
            }
            break;
        }
        case kOpTypeSampler: {
            if (storage->second != kStorageClassUniformConstant) {
                if (error) *error = "sampler is not in UniformConstant storage";
                return false;
            }
            if (!pixel_stage) {
                if (error) *error = "vertex-stage samplers are not supported";
                return false;
            }
            uint32_t reg = 0;
            if (!ParseRegisterName(name->second, "s", &reg)) {
                if (error) *error = "sampler variable name is not sN";
                return false;
            }
            if (reg > 7) {
                if (error) *error = "sampler register exceeds s7";
                return false;
            }
            const uint32_t bit = 1u << reg;
            if ((sampler_mask & bit) != 0) {
                if (error) *error = "duplicate sampler register";
                return false;
            }
            sampler_mask |= bit;
            resource.kind = 1;
            resource.reg = reg;
            resource.canonical_binding = kExternalPixelSamplerBinding + reg;
            ++counts->samplers;
            break;
        }
        case kOpTypeSampledImage: {
            // GLSL `sampler2D` compiles to a combined image sampler.
            if (storage->second != kStorageClassUniformConstant) {
                if (error) *error = "combined sampler is not in UniformConstant storage";
                return false;
            }
            if (!pixel_stage) {
                if (error) *error = "vertex-stage combined samplers are not supported";
                return false;
            }
            uint32_t reg = 0;
            if (!ParseRegisterName(name->second, "s", &reg)) {
                if (error) *error = "combined sampler name is not sN";
                return false;
            }
            if (reg > 7) {
                if (error) *error = "combined sampler register exceeds s7";
                return false;
            }
            const uint32_t bit = 1u << reg;
            if ((combined_mask & bit) != 0) {
                if (error) *error = "duplicate combined sampler register";
                return false;
            }
            combined_mask |= bit;
            resource.kind = 3;
            resource.reg = reg;
            resource.canonical_binding = kExternalPixelCombinedBinding + reg;
            ++counts->combined_samplers;
            break;
        }
        case kOpTypeImage: {
            if (storage->second != kStorageClassUniformConstant) {
                if (error) *error = "image is not in UniformConstant storage";
                return false;
            }
            if (!pixel_stage) {
                if (error) *error = "vertex-stage images are not supported";
                return false;
            }
            const auto sampled = image_sampled.find(pointer->second);
            const auto dim = image_dim.find(pointer->second);
            const auto arrayed = image_arrayed.find(pointer->second);
            const auto ms = image_ms.find(pointer->second);
            const bool supported_dim =
                dim != image_dim.end() &&
                (dim->second == 1 || dim->second == 2 || dim->second == 3);
            if (sampled == image_sampled.end() ||
                (sampled->second != 1 && sampled->second != 2) ||
                !supported_dim ||
                arrayed == image_arrayed.end() ||
                (dim->second == 1 && arrayed->second > 1) ||
                (dim->second == 3 && arrayed->second > 0) ||
                ms == image_ms.end() || ms->second != 0) {
                if (error) {
                    *error = "only 2D single-sample sampled images are supported"
                             " (sampled=" +
                             std::to_string(sampled == image_sampled.end() ? 99 : sampled->second) +
                             " dim=" +
                             std::to_string(dim == image_dim.end() ? 99 : dim->second) +
                             " arrayed=" +
                             std::to_string(arrayed == image_arrayed.end() ? 99 : arrayed->second) +
                             " ms=" +
                             std::to_string(ms == image_ms.end() ? 99 : ms->second) + ")";
                }
                return false;
            }
            const bool storage_image = sampled->second == 2;
            uint32_t reg = 0;
            if (!ParseRegisterName(name->second, storage_image ? "u" : "t",
                                   &reg)) {
                if (error) {
                    *error = storage_image ? "storage image name is not uN"
                                           : "image variable name is not tN";
                }
                return false;
            }
            if (reg > 7) {
                if (error) *error = storage_image
                                        ? "storage image register exceeds u7"
                                        : "image register exceeds t7";
                return false;
            }
            const uint32_t bit = 1u << reg;
            if (storage_image) {
                if ((uav_mask & bit) != 0) {
                    if (error) *error = "duplicate storage image register";
                    return false;
                }
                uav_mask |= bit;
                resource.kind = 4;
                resource.reg = reg;
                resource.canonical_binding = kExternalPixelUavBinding + reg;
                ++counts->uavs;
                break;
            }
            if ((image_mask & bit) != 0) {
                if (error) *error = "duplicate image register";
                return false;
            }
            image_mask |= bit;
            resource.kind = 2;
            resource.reg = reg;
            resource.canonical_binding = kExternalPixelImageBinding + reg;
            ++counts->images;
            break;
        }
        default:
            if (error) *error = "unsupported descriptor type";
            return false;
        }
        resources->push_back(resource);
    }
    counts->uniform_mask = uniform_mask;
    counts->sampler_mask = sampler_mask;
    counts->image_mask = image_mask;
    counts->combined_mask = combined_mask;
    counts->uav_mask = uav_mask;
    return true;
}

bool ApplyExternalStageBindings(std::vector<uint8_t>* spirv, bool pixel_stage,
                                ExternalStageBindingCounts* counts,
                                bool* changed) {
    if (counts) *counts = {};
    if (changed) *changed = false;
    if (spirv == nullptr) return false;
    if (spirv->size() < 5 * sizeof(uint32_t) ||
        spirv->size() % sizeof(uint32_t) != 0) {
        return false;
    }
    std::vector<uint32_t> words(spirv->size() / sizeof(uint32_t));
    std::memcpy(words.data(), spirv->data(), spirv->size());
    if (words[0] != kSpirvMagic) return false;

    std::vector<ExternalResource> resources;
    ExternalStageBindingCounts found;
    std::string error;
    if (!ParseExternalStageBindings(words, pixel_stage, &resources, &found,
                                    &error)) {
        return false;
    }
    if (counts) *counts = found;

    const uint32_t canonical_set = pixel_stage ? kExternalPixelSet : 0u;
    bool any_change = false;
    for (const auto& resource : resources) {
        if (words[resource.set_position] != canonical_set) {
            words[resource.set_position] = canonical_set;
            any_change = true;
        }
        if (words[resource.binding_position] != resource.canonical_binding) {
            words[resource.binding_position] = resource.canonical_binding;
            any_change = true;
        }
    }
    if (any_change) {
        std::memcpy(spirv->data(), words.data(), words.size() * sizeof(uint32_t));
        if (changed) *changed = true;
    }
    return true;
}

} // namespace

bool CanonicalizeExternalVertexBindings(std::vector<uint8_t>* spirv,
                                        ExternalStageBindingCounts* counts,
                                        bool* changed) {
    return ApplyExternalStageBindings(spirv, false, counts, changed);
}

bool CanonicalizeExternalPixelBindings(std::vector<uint8_t>* spirv,
                                       ExternalStageBindingCounts* counts,
                                       bool* changed) {
    return ApplyExternalStageBindings(spirv, true, counts, changed);
}

bool EnumerateExternalVertexInputs(const std::vector<uint8_t>& spirv,
                                   std::vector<ExternalVertexInput>* inputs,
                                   std::string* error) {
    if (inputs) inputs->clear();
    if (spirv.size() < 5 * sizeof(uint32_t) ||
        spirv.size() % sizeof(uint32_t) != 0) {
        if (error) *error = "SPIR-V size is invalid";
        return false;
    }
    const size_t word_count = spirv.size() / sizeof(uint32_t);
    std::vector<uint32_t> words(word_count);
    std::memcpy(words.data(), spirv.data(), spirv.size());
    if (words[0] != kSpirvMagic) {
        if (error) *error = "SPIR-V magic is invalid";
        return false;
    }

    std::unordered_map<uint32_t, std::string> names;
    std::unordered_map<uint32_t, uint32_t> variable_storage;
    std::unordered_map<uint32_t, uint32_t> locations;
    std::unordered_map<uint32_t, bool> builtins;
    for (size_t i = 5; i < words.size();) {
        const uint32_t instruction = words[i];
        const uint32_t count = instruction >> 16;
        const uint32_t opcode = instruction & 0xFFFFu;
        if (count == 0 || i + count > words.size()) {
            if (error) *error = "malformed SPIR-V instruction stream";
            return false;
        }
        if (opcode == kOpName && count >= 3) {
            names[words[i + 1]] = ReadSpirvString(words, i + 2, i + count);
        } else if (opcode == kOpVariable && count >= 4) {
            variable_storage[words[i + 2]] = words[i + 3];
        } else if (opcode == kOpDecorate && count >= 3) {
            const uint32_t id = words[i + 1];
            const uint32_t decoration = words[i + 2];
            if (count >= 4 && decoration == kDecorationLocation) {
                if (!locations.emplace(id, words[i + 3]).second) {
                    if (error) *error = "duplicate Location decoration";
                    return false;
                }
            } else if (decoration == kDecorationBuiltIn) {
                builtins[id] = true;
            }
        }
        i += count;
    }

    for (const auto& [id, location] : locations) {
        const auto storage = variable_storage.find(id);
        if (storage == variable_storage.end() ||
            storage->second != kStorageClassInput) {
            continue;
        }
        if (builtins.find(id) != builtins.end()) continue;
        const auto name = names.find(id);
        if (name == names.end() || name->second.empty()) {
            if (error) *error = "vertex input has no OpName";
            return false;
        }
        if (inputs) inputs->push_back({location, name->second});
    }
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

    std::string pattern_key;
    for (const auto& token : pattern) {
        pattern_key += platform::Utf8FromWide(token) + '\x1f';
    }
    const std::string cache_key = result.backend_path + "|" + pattern_key + "|" +
                                  request.profile + "|" +
                                  std::to_string(result.input_checksum) + "|" +
                                  std::to_string(result.input_bytes);
    {
        std::lock_guard<std::mutex> lock(TranslationCache().mutex);
        const auto found = TranslationCache().entries.find(cache_key);
        if (found != TranslationCache().entries.end() && TranslationCacheEnabled()) {
            DxbcSpirvResult cached = found->second;
            cached.duration_ms = 0.0;
            return cached;
        }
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
    {
        std::lock_guard<std::mutex> lock(TranslationCache().mutex);
        auto& entries = TranslationCache().entries;
        if (TranslationCacheEnabled()) {
            if (entries.size() >= 256) entries.clear();
            entries.emplace(cache_key, result);
        }
    }
    return result;
}

} // namespace vultra::translate
