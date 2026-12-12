#include "vultra/translate/d3d9_shader.hpp"

#include <array>
#include <cstring>
#include <initializer_list>
#include <unordered_map>
#include <vector>

namespace vultra::translate {
namespace {

constexpr uint32_t kMagic = 0x07230203u;

// SPIR-V opcodes used by the emitter.
constexpr uint32_t kOpCapability = 17;
constexpr uint32_t kOpMemoryModel = 14;
constexpr uint32_t kOpEntryPoint = 15;
constexpr uint32_t kOpExecutionMode = 16;
constexpr uint32_t kOpDecorate = 71;
constexpr uint32_t kOpTypeVoid = 19;
constexpr uint32_t kOpTypeFloat = 22;
constexpr uint32_t kOpTypeVector = 23;
constexpr uint32_t kOpTypePointer = 32;
constexpr uint32_t kOpTypeFunction = 33;
constexpr uint32_t kOpConstant = 43;
constexpr uint32_t kOpConstantComposite = 44;
constexpr uint32_t kOpFunction = 54;
constexpr uint32_t kOpLabel = 248;
constexpr uint32_t kOpReturn = 253;
constexpr uint32_t kOpFunctionEnd = 56;
constexpr uint32_t kOpVariable = 59;
constexpr uint32_t kOpLoad = 61;
constexpr uint32_t kOpStore = 62;
constexpr uint32_t kOpVectorShuffle = 79;
constexpr uint32_t kOpCompositeConstruct = 80;
constexpr uint32_t kOpCompositeExtract = 81;
constexpr uint32_t kOpExtInstImport = 11;
constexpr uint32_t kOpExtInst = 12;
constexpr uint32_t kOpFNegate = 127;
constexpr uint32_t kOpFDiv = 136;
constexpr uint32_t kOpFAdd = 129;
constexpr uint32_t kOpFMul = 133;
constexpr uint32_t kOpDot = 148;

constexpr uint32_t kCapabilityShader = 1;
constexpr uint32_t kAddressingLogical = 0;
constexpr uint32_t kMemoryModelGlsl450 = 1;
constexpr uint32_t kExecutionModelVertex = 0;
constexpr uint32_t kExecutionModelFragment = 4;
constexpr uint32_t kExecutionModeOriginUpperLeft = 7;
constexpr uint32_t kDecorationBuiltIn = 11;
constexpr uint32_t kDecorationLocation = 30;
constexpr uint32_t kBuiltInPosition = 0;
constexpr uint32_t kStorageClassInput = 1;
constexpr uint32_t kStorageClassOutput = 3;
constexpr uint32_t kStorageClassPrivate = 6;

struct Builder {
    std::vector<uint32_t> words = {kMagic, 0x00010000u, 0u, 0u, 0u};
    uint32_t bound = 1;

    uint32_t Id() { return bound++; }

    void Emit(uint32_t opcode, std::initializer_list<uint32_t> operands) {
        words.push_back((static_cast<uint32_t>(operands.size() + 1) << 16) |
                        opcode);
        words.insert(words.end(), operands.begin(), operands.end());
    }

    void EmitVector(uint32_t opcode, const std::vector<uint32_t>& operands) {
        words.push_back((static_cast<uint32_t>(operands.size() + 1) << 16) |
                        opcode);
        words.insert(words.end(), operands.begin(), operands.end());
    }

    std::vector<uint8_t> Finish() {
        words[3] = bound;
        std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
        std::memcpy(bytes.data(), words.data(), bytes.size());
        return bytes;
    }
};

// Register classes after normalizing the split type field.
enum class RegClass {
    Temp,
    Input,
    Constant,
    AttributeOutput,
    PositionOutput,
    ColorOutput,
    Unknown
};

struct Operand {
    RegClass reg_class = RegClass::Unknown;
    uint32_t reg = 0;
    uint32_t swizzle = 0xE4;
    uint32_t write_mask = 0xF;
    bool negate = false;
    bool abs = false;
    bool modifier_unsupported = false;
};

constexpr uint32_t kOpcodeNop = 0;
constexpr uint32_t kOpcodeMov = 1;
constexpr uint32_t kOpcodeAdd = 2;
constexpr uint32_t kOpcodeMad = 4;
constexpr uint32_t kOpcodeRcp = 6;
constexpr uint32_t kOpcodeRsq = 7;
constexpr uint32_t kOpcodeMul = 5;
constexpr uint32_t kOpcodeDp4 = 9;
constexpr uint32_t kOpcodeMin = 10;
constexpr uint32_t kOpcodeMax = 11;
constexpr uint32_t kOpcodeExp = 14;
constexpr uint32_t kOpcodeLog = 15;
constexpr uint32_t kOpcodeFrc = 19;  // D3DSIO_FRC (17 is DST)
constexpr uint32_t kOpcodeDcl = 31;
constexpr uint32_t kOpcodeDef = 81;
constexpr uint32_t kOpcodeComment = 0xFFFE;
constexpr uint32_t kOpcodeEnd = 0xFFFF;

RegClass ClassifyRegister(uint32_t type) {
    switch (type) {
    case 0: return RegClass::Temp;
    case 1: return RegClass::Input;
    case 2: return RegClass::Constant;
    case 4: return RegClass::PositionOutput;   // RASTOUT
    case 5: return RegClass::AttributeOutput;  // ATTROUT
    case 8: return RegClass::ColorOutput;      // COLOROUT
    default: return RegClass::Unknown;
    }
}

Operand DecodeOperand(uint32_t token, bool destination) {
    Operand operand;
    const uint32_t type =
        ((token >> 28) & 0x7u) | ((token >> 8) & 0x18u);
    operand.reg_class = ClassifyRegister(type);
    operand.reg = token & 0x7FFu;
    operand.swizzle = (token >> 16) & 0xFFu;
    operand.write_mask = (token >> 16) & 0xFu;
    const uint32_t modifier = (token >> 24) & 0xFu;
    if (!destination) {
        operand.negate = modifier == 1 || modifier == 12;  // NEG, ABSNEG
        operand.abs = modifier == 11 || modifier == 12;    // ABS, ABSNEG
        operand.modifier_unsupported =
            modifier != 0 && modifier != 1 && modifier != 11 && modifier != 12;
    }
    return operand;
}

std::array<uint32_t, 4> DecodeSwizzle(uint32_t swizzle) {
    return {swizzle & 0x3u, (swizzle >> 2) & 0x3u, (swizzle >> 4) & 0x3u,
            (swizzle >> 6) & 0x3u};
}

struct Emitter {
    Builder builder;
    bool pixel_stage = false;
    uint32_t type_void = 0;
    uint32_t type_float = 0;
    uint32_t type_vec4 = 0;
    uint32_t type_function = 0;
    uint32_t type_ptr_private = 0;
    uint32_t type_ptr_input = 0;
    uint32_t type_ptr_output = 0;
    uint32_t main_function = 0;
    uint32_t zero_float = 0;
    uint32_t zero_vec4 = 0;
    uint32_t one_vec4 = 0;
    uint32_t ext_inst_set = 0;
    std::unordered_map<uint32_t, uint32_t> variables;
    std::vector<uint32_t> interface_ids;
    std::string error;

    static uint32_t Key(RegClass reg_class, uint32_t reg) {
        return (static_cast<uint32_t>(reg_class) << 16) | reg;
    }

    bool Fail(const std::string& message) {
        if (error.empty()) error = message;
        return false;
    }

    uint32_t Variable(RegClass reg_class, uint32_t reg, bool* ok) {
        const uint32_t key = Key(reg_class, reg);
        const auto found = variables.find(key);
        if (found != variables.end()) {
            *ok = true;
            return found->second;
        }
        uint32_t pointer_type = type_ptr_private;
        uint32_t storage = kStorageClassPrivate;
        bool interface = false;
        if (reg_class == RegClass::Input) {
            pointer_type = type_ptr_input;
            storage = kStorageClassInput;
            interface = true;
        } else if (reg_class == RegClass::AttributeOutput ||
                   reg_class == RegClass::PositionOutput ||
                   reg_class == RegClass::ColorOutput) {
            pointer_type = type_ptr_output;
            storage = kStorageClassOutput;
            interface = true;
        }
        const uint32_t variable = builder.Id();
        builder.Emit(kOpVariable, {pointer_type, variable, storage});
        if (reg_class == RegClass::Input ||
            reg_class == RegClass::AttributeOutput ||
            reg_class == RegClass::ColorOutput) {
            builder.Emit(kOpDecorate, {variable, kDecorationLocation, reg});
        } else if (reg_class == RegClass::PositionOutput) {
            if (reg != 0) return Fail("only oPos (rasterizer output 0) is supported");
            builder.Emit(kOpDecorate, {variable, kDecorationBuiltIn, kBuiltInPosition});
        }
        if (interface) interface_ids.push_back(variable);
        variables[key] = variable;
        *ok = true;
        return variable;
    }

    uint32_t Load(uint32_t variable) {
        const uint32_t value = builder.Id();
        builder.Emit(kOpLoad, {type_vec4, value, variable});
        return value;
    }

    void Store(uint32_t variable, uint32_t value) {
        builder.Emit(kOpStore, {variable, value});
    }

    uint32_t Extract(uint32_t value, uint32_t component) {
        const uint32_t result = builder.Id();
        builder.Emit(kOpCompositeExtract, {type_float, result, value, component});
        return result;
    }

    uint32_t Swizzle(uint32_t value, uint32_t swizzle) {
        const auto indices = DecodeSwizzle(swizzle);
        const uint32_t result = builder.Id();
        builder.Emit(kOpVectorShuffle,
                     {type_vec4, result, value, value, indices[0], indices[1],
                      indices[2], indices[3]});
        return result;
    }

    uint32_t ExtInst(uint32_t instruction,
                     const std::vector<uint32_t>& operands) {
        std::vector<uint32_t> params = {type_vec4, builder.Id(), ext_inst_set,
                                        instruction};
        params.insert(params.end(), operands.begin(), operands.end());
        const uint32_t result = params[1];
        builder.EmitVector(kOpExtInst, params);
        return result;
    }

    bool LoadOperand(const Operand& operand, uint32_t* value) {
        bool ok = false;
        const uint32_t variable = Variable(operand.reg_class, operand.reg, &ok);
        if (!ok) return false;
        if (operand.modifier_unsupported) {
            return Fail("unsupported source modifier");
        }
        uint32_t loaded = Swizzle(Load(variable), operand.swizzle);
        if (operand.abs) {
            loaded = ExtInst(4, {loaded});  // GLSL.std.450 FAbs
        }
        if (operand.negate) {
            const uint32_t negated = builder.Id();
            builder.Emit(kOpFNegate, {type_vec4, negated, loaded});
            *value = negated;
        } else {
            *value = loaded;
        }
        return true;
    }

    bool StoreOperand(const Operand& operand, uint32_t value) {
        bool ok = false;
        const uint32_t variable = Variable(operand.reg_class, operand.reg, &ok);
        if (!ok) return false;
        if (operand.write_mask == 0xFu) {
            Store(variable, value);
            return true;
        }
        const uint32_t current = Load(variable);
        std::array<uint32_t, 4> components{};
        for (uint32_t i = 0; i < 4; ++i) {
            components[i] = (operand.write_mask & (1u << i)) != 0
                                ? Extract(value, i)
                                : Extract(current, i);
        }
        const uint32_t composed = builder.Id();
        builder.Emit(kOpCompositeConstruct,
                     {type_vec4, composed, components[0], components[1],
                      components[2], components[3]});
        Store(variable, composed);
        return true;
    }
};

} // namespace

D3d9ShaderTranslation TranslateD3d9Shader(const std::vector<uint8_t>& bytecode,
                                         bool pixel_stage) {
    D3d9ShaderTranslation result;
    if (bytecode.size() < 2 * sizeof(uint32_t) ||
        bytecode.size() % sizeof(uint32_t) != 0) {
        result.error = "shader bytecode is too short or misaligned";
        return result;
    }
    std::vector<uint32_t> words(bytecode.size() / sizeof(uint32_t));
    std::memcpy(words.data(), bytecode.data(), bytecode.size());
    // Version token: upper 16 bits are the shader type (0xFFFE vertex,
    // 0xFFFF pixel), bits 8-15 the major and bits 0-7 the minor version.
    const uint32_t version = words[0];
    const uint32_t shader_type = version >> 16;
    const uint32_t major_version = (version >> 8) & 0xFFu;
    if (shader_type != (pixel_stage ? 0xFFFFu : 0xFFFEu) || major_version != 2) {
        result.error = pixel_stage ? "not a ps_2_0 shader"
                                   : "not a vs_2_0 shader";
        return result;
    }

    Emitter emitter;
    emitter.pixel_stage = pixel_stage;
    Builder& builder = emitter.builder;

    emitter.type_void = builder.Id();
    builder.Emit(kOpTypeVoid, {emitter.type_void});
    emitter.type_function = builder.Id();
    builder.Emit(kOpTypeFunction, {emitter.type_function, emitter.type_void});
    emitter.type_float = builder.Id();
    builder.Emit(kOpTypeFloat, {emitter.type_float, 32});
    emitter.type_vec4 = builder.Id();
    builder.Emit(kOpTypeVector, {emitter.type_vec4, emitter.type_float, 4});
    emitter.type_ptr_private = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_private, kStorageClassPrivate,
                                  emitter.type_vec4});
    emitter.type_ptr_input = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_input, kStorageClassInput,
                                  emitter.type_vec4});
    emitter.type_ptr_output = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_output, kStorageClassOutput,
                                  emitter.type_vec4});
    emitter.zero_float = builder.Id();
    builder.Emit(kOpConstant, {emitter.type_float, emitter.zero_float, 0u});
    emitter.zero_vec4 = builder.Id();
    builder.Emit(kOpConstantComposite,
                 {emitter.type_vec4, emitter.zero_vec4, emitter.zero_float,
                  emitter.zero_float, emitter.zero_float, emitter.zero_float});
    const uint32_t one_float = builder.Id();
    builder.Emit(kOpConstant, {emitter.type_float, one_float, 0x3F800000u});
    emitter.one_vec4 = builder.Id();
    builder.Emit(kOpConstantComposite,
                 {emitter.type_vec4, emitter.one_vec4, one_float, one_float,
                  one_float, one_float});
    emitter.ext_inst_set = builder.Id();

    // Pass 1 over the token stream: declare every register variable in the
    // globals section and materialize def constants. Nothing is executed yet.
    std::unordered_map<uint32_t, uint32_t> def_values;
    bool saw_end = false;
    size_t i = 1;
    while (i < words.size()) {
        const uint32_t token = words[i];
        const uint32_t opcode = token & 0xFFFFu;
        if (opcode == kOpcodeEnd) {
            saw_end = true;
            break;
        }
        if (opcode == kOpcodeComment) {
            i += 1 + ((token >> 16) & 0x7FFFu);
            continue;
        }
        const uint32_t length = (token >> 24) & 0xFu;
        if (i + length >= words.size()) {
            result.error = "truncated shader instruction";
            return result;
        }
        const uint32_t* params = words.data() + i + 1;
        if (opcode == kOpcodeDef) {
            if (length != 5) {
                result.error = "def has an unexpected length";
                return result;
            }
            const Operand dest = DecodeOperand(params[0], true);
            if (dest.reg_class != RegClass::Constant) {
                result.error = "def destination is not a constant register";
                return result;
            }
            bool ok = false;
            emitter.Variable(dest.reg_class, dest.reg, &ok);
            if (!ok) {
                result.error = emitter.error.empty() ? "def variable failure"
                                                     : emitter.error;
                return result;
            }
            uint32_t components[4] = {};
            for (int c = 0; c < 4; ++c) {
                float value = 0.0f;
                std::memcpy(&value, &params[1 + c], sizeof(value));
                uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                components[c] = builder.Id();
                builder.Emit(kOpConstant,
                             {emitter.type_float, components[c], bits});
            }
            const uint32_t constant = builder.Id();
            builder.Emit(kOpConstantComposite,
                         {emitter.type_vec4, constant, components[0],
                          components[1], components[2], components[3]});
            def_values[dest.reg] = constant;
        } else if (opcode != kOpcodeNop) {
            for (uint32_t op = 0; op < length; ++op) {
                const Operand operand =
                    DecodeOperand(params[op], op == 0 && opcode != kOpcodeDcl);
                bool ok = false;
                emitter.Variable(operand.reg_class, operand.reg, &ok);
            }
        }
        i += 1 + length;
    }
    if (!saw_end) {
        result.error = "shader token stream has no end token";
        return result;
    }

    emitter.main_function = builder.Id();
    builder.Emit(kOpFunction, {emitter.type_void, emitter.main_function, 0u,
                               emitter.type_function});
    const uint32_t label = builder.Id();
    builder.Emit(kOpLabel, {label});

    // Zero-initialize private registers so a read before a write is defined.
    for (const auto& [key, variable] : emitter.variables) {
        (void)key;
        bool interface = false;
        for (const uint32_t id : emitter.interface_ids) {
            if (id == variable) interface = true;
        }
        if (!interface) emitter.Store(variable, emitter.zero_vec4);
    }

    // Pass 2: emit the arithmetic.
    i = 1;
    while (i < words.size()) {
        const uint32_t token = words[i];
        const uint32_t opcode = token & 0xFFFFu;
        if (opcode == kOpcodeEnd) break;
        if (opcode == kOpcodeComment) {
            i += 1 + ((token >> 16) & 0x7FFFu);
            continue;
        }
        const uint32_t length = (token >> 24) & 0xFu;
        const uint32_t* params = words.data() + i + 1;
        const bool predicated = (token & 0x10000000u) != 0;
        if (predicated) {
            result.error = "predicated instructions are not supported";
            return result;
        }
        if (opcode == kOpcodeNop || opcode == kOpcodeDcl) {
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeDef) {
            const Operand dest = DecodeOperand(params[0], true);
            bool ok = false;
            const uint32_t variable =
                emitter.Variable(dest.reg_class, dest.reg, &ok);
            const auto found = def_values.find(dest.reg);
            if (!ok || found == def_values.end()) {
                result.error = "def constant was not materialized";
                return result;
            }
            emitter.Store(variable, found->second);
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        uint32_t source_count = 0;
        switch (opcode) {
        case kOpcodeMov: source_count = 1; break;
        case kOpcodeAdd:
        case kOpcodeMul:
        case kOpcodeDp4: source_count = 2; break;
        case kOpcodeMad: source_count = 3; break;
        case kOpcodeMin:
        case kOpcodeMax: source_count = 2; break;
        case kOpcodeRcp:
        case kOpcodeRsq:
        case kOpcodeExp:
        case kOpcodeLog:
        case kOpcodeFrc: source_count = 1; break;
        default:
            result.error = "unsupported opcode " + std::to_string(opcode);
            return result;
        }
        if (length != 1 + source_count) {
            result.error = "instruction length does not match its operands";
            return result;
        }
        const Operand dest = DecodeOperand(params[0], true);
        std::array<uint32_t, 3> sources{};
        for (uint32_t s = 0; s < source_count; ++s) {
            const Operand source = DecodeOperand(params[1 + s], false);
            if (!emitter.LoadOperand(source, &sources[s])) {
                result.error = emitter.error.empty() ? "load operand failure"
                                                     : emitter.error;
                return result;
            }
        }
        uint32_t value = 0;
        if (opcode == kOpcodeMov) {
            value = sources[0];
        } else if (opcode == kOpcodeAdd) {
            value = builder.Id();
            builder.Emit(kOpFAdd, {emitter.type_vec4, value, sources[0], sources[1]});
        } else if (opcode == kOpcodeMul) {
            value = builder.Id();
            builder.Emit(kOpFMul, {emitter.type_vec4, value, sources[0], sources[1]});
        } else if (opcode == kOpcodeMad) {
            const uint32_t product = builder.Id();
            builder.Emit(kOpFMul, {emitter.type_vec4, product, sources[0], sources[1]});
            value = builder.Id();
            builder.Emit(kOpFAdd, {emitter.type_vec4, value, product, sources[2]});
        } else if (opcode == kOpcodeMin) {
            value = emitter.ExtInst(37, {sources[0], sources[1]});  // FMin
        } else if (opcode == kOpcodeMax) {
            value = emitter.ExtInst(40, {sources[0], sources[1]});  // FMax
        } else if (opcode == kOpcodeFrc) {
            value = emitter.ExtInst(10, {sources[0]});  // Fract
        } else if (opcode == kOpcodeExp) {
            value = emitter.ExtInst(29, {sources[0]});  // Exp2
        } else if (opcode == kOpcodeLog) {
            value = emitter.ExtInst(30, {sources[0]});  // Log2
        } else if (opcode == kOpcodeRsq) {
            value = emitter.ExtInst(32, {sources[0]});  // InverseSqrt
        } else if (opcode == kOpcodeRcp) {
            value = builder.Id();
            builder.Emit(kOpFDiv,
                         {emitter.type_vec4, value, emitter.one_vec4, sources[0]});
        } else {  // dp4
            const uint32_t dot = builder.Id();
            builder.Emit(kOpDot, {emitter.type_float, dot, sources[0], sources[1]});
            value = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, value, dot, dot, dot, dot});
        }
        if (!emitter.StoreOperand(dest, value)) {
            result.error = emitter.error.empty() ? "store operand failure"
                                                 : emitter.error;
            return result;
        }
        ++result.instruction_count;
        i += 1 + length;
    }

    builder.Emit(kOpReturn, {});
    builder.Emit(kOpFunctionEnd, {});

    // Partition the generated instructions: OpDecorate belongs to the
    // annotation section, which must precede types and globals.
    std::vector<uint32_t> decorations;
    std::vector<uint32_t> body;
    const std::vector<uint32_t>& generated = builder.words;
    for (size_t word = 5; word < generated.size();) {
        const uint32_t instruction = generated[word];
        const uint32_t count = instruction >> 16;
        if (count == 0 || word + count > generated.size()) break;
        std::vector<uint32_t>& target =
            (instruction & 0xFFFFu) == kOpDecorate ? decorations : body;
        target.insert(target.end(), generated.begin() + word,
                      generated.begin() + word + count);
        word += count;
    }
    Builder module;
    module.bound = builder.bound;
    module.Emit(kOpCapability, {kCapabilityShader});
    module.Emit(kOpExtInstImport,
                {emitter.ext_inst_set, 0x4C534C47u, 0x6474732Eu,
                 0x3035342Eu, 0u});
    module.Emit(kOpMemoryModel, {kAddressingLogical, kMemoryModelGlsl450});
    {
        std::vector<uint32_t> entry_operands = {
            static_cast<uint32_t>(pixel_stage ? kExecutionModelFragment
                                              : kExecutionModelVertex),
            emitter.main_function, 0x6E69616Du /* "main" */, 0u};
        for (const uint32_t id : emitter.interface_ids) {
            entry_operands.push_back(id);
        }
        module.words.push_back(
            (static_cast<uint32_t>(entry_operands.size() + 1) << 16) |
            kOpEntryPoint);
        module.words.insert(module.words.end(), entry_operands.begin(),
                            entry_operands.end());
    }
    if (pixel_stage) {
        module.Emit(kOpExecutionMode,
                    {emitter.main_function, kExecutionModeOriginUpperLeft});
    }
    module.words.insert(module.words.end(), decorations.begin(), decorations.end());
    module.words.insert(module.words.end(), body.begin(), body.end());
    result.spirv = module.Finish();
    result.success = true;
    return result;
}

} // namespace vultra::translate
