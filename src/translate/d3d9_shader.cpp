#include "vultra/translate/d3d9_shader.hpp"

#include <array>
#include <cstring>
#include <initializer_list>
#include <unordered_map>
#include <unordered_set>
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
constexpr uint32_t kOpFunctionCall = 57;
constexpr uint32_t kOpAccessChain = 65;
constexpr uint32_t kOpDPdx = 207;
constexpr uint32_t kOpDPdy = 208;
constexpr uint32_t kOpIAdd = 128;
constexpr uint32_t kOpConvertFToS = 110;
constexpr uint32_t kOpTypeArray = 28;
constexpr uint32_t kOpTypeInt = 21;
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
constexpr uint32_t kOpName = 5;
constexpr uint32_t kOpTypeImage = 25;
constexpr uint32_t kOpTypeSampler = 26;
constexpr uint32_t kOpTypeSampledImage = 27;
constexpr uint32_t kOpSampledImage = 86;
constexpr uint32_t kOpImageSampleImplicitLod = 87;
constexpr uint32_t kOpImageSampleExplicitLod = 88;
constexpr uint32_t kOpFNegate = 127;
constexpr uint32_t kOpFDiv = 136;
constexpr uint32_t kOpFSub = 131;
constexpr uint32_t kOpFAdd = 129;
constexpr uint32_t kOpFMul = 133;
constexpr uint32_t kOpDot = 148;
constexpr uint32_t kOpTypeBool = 20;
constexpr uint32_t kOpSelect = 169;
constexpr uint32_t kOpLogicalNot = 168;
constexpr uint32_t kOpAny = 154;
constexpr uint32_t kOpSelectionMerge = 247;
constexpr uint32_t kOpBranchConditional = 250;
constexpr uint32_t kOpKill = 252;
constexpr uint32_t kOpFOrdLessThan = 184;
constexpr uint32_t kOpFOrdLessThanEqual = 188;
constexpr uint32_t kOpFOrdEqual = 180;
constexpr uint32_t kOpFOrdNotEqual = 182;
constexpr uint32_t kOpBranch = 249;
constexpr uint32_t kOpLoopMerge = 246;
constexpr uint32_t kOpFOrdGreaterThan = 186;
constexpr uint32_t kOpFOrdGreaterThanEqual = 190;

constexpr uint32_t kCapabilityShader = 1;
constexpr uint32_t kAddressingLogical = 0;
constexpr uint32_t kMemoryModelGlsl450 = 1;
constexpr uint32_t kExecutionModelVertex = 0;
constexpr uint32_t kExecutionModelFragment = 4;
constexpr uint32_t kExecutionModeOriginUpperLeft = 7;
constexpr uint32_t kDecorationBuiltIn = 11;
constexpr uint32_t kDecorationLocation = 30;
constexpr uint32_t kDecorationBinding = 33;
constexpr uint32_t kDecorationDescriptorSet = 34;
constexpr uint32_t kBuiltInPosition = 0;
constexpr uint32_t kBuiltInFragCoord = 15;
constexpr uint32_t kStorageClassUniformConstant = 0;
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
    TextureInput,
    TextureImage,
    Sampler,
    TexcrdOutput,
    BoolConstant,
    LoopCounter,
    PositionInput,
    Predicate,
    Unknown
};

struct Operand {
    RegClass reg_class = RegClass::Unknown;
    uint32_t reg = 0;
    uint32_t swizzle = 0xE4;
    uint32_t write_mask = 0xF;
    bool negate = false;
    bool abs = false;
    bool relative = false;
    uint32_t address_component = 0;
    bool has_address_token = false;
    uint32_t address_token = 0;
    bool bias = false;
    bool divide_z = false;
    bool divide_w = false;
    bool modifier_unsupported = false;
};

constexpr uint32_t kOpcodeNop = 0;
constexpr uint32_t kOpcodeMov = 1;
constexpr uint32_t kOpcodeAdd = 2;
constexpr uint32_t kOpcodeMad = 4;
constexpr uint32_t kOpcodeRcp = 6;
constexpr uint32_t kOpcodeRsq = 7;
constexpr uint32_t kOpcodeMul = 5;
constexpr uint32_t kOpcodeDp3 = 8;
constexpr uint32_t kOpcodeDp4 = 9;
constexpr uint32_t kOpcodeSlt = 12;
constexpr uint32_t kOpcodeSge = 13;
constexpr uint32_t kOpcodeLrp = 18;
constexpr uint32_t kOpcodePow = 32;
constexpr uint32_t kOpcodeCrs = 33;
constexpr uint32_t kOpcodeSgn = 34;
constexpr uint32_t kOpcodeMova = 46;
constexpr uint32_t kOpcodeLoop = 27;
constexpr uint32_t kOpcodeEndloop = 29;
constexpr uint32_t kOpcodeRep = 38;
constexpr uint32_t kOpcodeEndrep = 39;
constexpr uint32_t kOpcodeIf = 40;
constexpr uint32_t kOpcodeIfc = 41;
constexpr uint32_t kOpcodeElse = 42;
constexpr uint32_t kOpcodeEndif = 43;
constexpr uint32_t kOpcodeDefb = 47;
constexpr uint32_t kOpcodeDefi = 48;
constexpr uint32_t kOpcodeAbs = 35;
constexpr uint32_t kOpcodeNrm = 36;
constexpr uint32_t kOpcodeSincos = 37;
constexpr uint32_t kOpcodeExpp = 78;
constexpr uint32_t kOpcodeLogp = 79;
constexpr uint32_t kOpcodeM4x4 = 20;
constexpr uint32_t kOpcodeM4x3 = 21;
constexpr uint32_t kOpcodeM3x4 = 22;
constexpr uint32_t kOpcodeM3x3 = 23;
constexpr uint32_t kOpcodeM3x2 = 24;
constexpr uint32_t kOpcodeCall = 25;
constexpr uint32_t kOpcodeCallnz = 26;
constexpr uint32_t kOpcodeRet = 28;
constexpr uint32_t kOpcodeLabel = 30;
constexpr uint32_t kOpcodeBreak = 44;
constexpr uint32_t kOpcodeBreakc = 45;
constexpr uint32_t kOpcodeBreakp = 96;
constexpr uint32_t kOpcodeCmp = 88;
constexpr uint32_t kOpcodeDp2add = 90;
constexpr uint32_t kOpcodeLit = 16;
constexpr uint32_t kOpcodeDst = 17;
constexpr uint32_t kOpcodeDsx = 91;
constexpr uint32_t kOpcodeDsy = 92;
constexpr uint32_t kOpcodeSetp = 94;
constexpr uint32_t kOpcodeMin = 10;
constexpr uint32_t kOpcodeMax = 11;
constexpr uint32_t kOpcodeExp = 14;
constexpr uint32_t kOpcodeLog = 15;
constexpr uint32_t kOpcodeFrc = 19;  // D3DSIO_FRC (17 is DST)
constexpr uint32_t kOpcodeDcl = 31;
constexpr uint32_t kOpcodeTex = 66;  // D3DSIO_TEX (texld)
constexpr uint32_t kOpcodeTexldd = 93;
constexpr uint32_t kOpcodeTexldl = 95;
constexpr uint32_t kOpcodeTexkill = 65;
constexpr uint32_t kOpcodeDef = 81;
constexpr uint32_t kOpcodeComment = 0xFFFE;
constexpr uint32_t kOpcodeEnd = 0xFFFF;

RegClass ClassifyRegister(uint32_t type, bool pixel_stage) {
    switch (type) {
    case 0: return RegClass::Temp;
    case 1: return RegClass::Input;
    case 2: return RegClass::Constant;
    case 3:
        // ADDR in a vertex shader, texture register tN in a pixel shader.
        return pixel_stage ? RegClass::TextureInput : RegClass::Unknown;
    case 4: return RegClass::PositionOutput;   // RASTOUT
    case 5: return RegClass::AttributeOutput;  // ATTROUT
    case 6: return RegClass::TexcrdOutput;     // TEXCRDOUT
    case 8: return RegClass::ColorOutput;      // COLOROUT
    case 10: return RegClass::Sampler;
    case 14: return RegClass::BoolConstant;
    case 15: return RegClass::LoopCounter;
    case 19: return RegClass::Predicate;
    case 17: return RegClass::PositionInput;  // MISCTYPE (vPos / vFace)
    default: return RegClass::Unknown;
    }
}

Operand DecodeOperand(uint32_t token, bool destination, bool pixel_stage) {
    Operand operand;
    const uint32_t type =
        ((token >> 28) & 0x7u) | ((token >> 8) & 0x18u);
    operand.reg_class = ClassifyRegister(type, pixel_stage);
    operand.reg = token & 0x7FFu;
    operand.swizzle = (token >> 16) & 0xFFu;
    operand.write_mask = (token >> 16) & 0xFu;
    operand.relative = (token & 0x2000u) != 0;  // D3DVS_ADDRESSMODE_RELATIVE
    operand.address_component = (token >> 11) & 0x3u;
    const uint32_t modifier = (token >> 24) & 0xFu;
    if (!destination) {
        operand.negate = modifier == 1 || modifier == 12;  // NEG, ABSNEG
        operand.abs = modifier == 11 || modifier == 12;    // ABS, ABSNEG
        operand.bias = modifier == 2;                      // BIAS
        operand.divide_z = modifier == 9;                   // DZ
        operand.divide_w = modifier == 10;                  // DW
        operand.modifier_unsupported =
            modifier != 0 && modifier != 1 && modifier != 2 && modifier != 9 &&
            modifier != 10 && modifier != 11 && modifier != 12;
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
    uint32_t type_vec2 = 0;
    uint32_t type_function = 0;
    uint32_t type_ptr_private = 0;
    uint32_t type_ptr_input = 0;
    uint32_t type_ptr_output = 0;
    uint32_t main_function = 0;
    uint32_t zero_float = 0;
    uint32_t zero_vec4 = 0;
    uint32_t one_vec4 = 0;
    uint32_t ext_inst_set = 0;
    uint32_t type_int = 0;
    uint32_t type_constant_array = 0;
    uint32_t type_ptr_constant_array = 0;
    uint32_t constant_array = 0;
    std::unordered_map<uint32_t, uint32_t> int_constants;
    uint32_t type_bool = 0;
    uint32_t type_bvec4 = 0;
    uint32_t type_vec3 = 0;
    uint32_t type_image_cube = 0;
    uint32_t type_image_3d = 0;
    uint32_t type_ptr_uc_cube = 0;
    uint32_t type_ptr_uc_3d = 0;
    // Texture dimension per sampler register from its dcl (2 2D, 3 cube,
    // 4 volume).
    std::unordered_map<uint32_t, uint32_t> sampler_dimensions;
    uint32_t type_sampler = 0;
    uint32_t type_image = 0;
    uint32_t type_sampled_image = 0;
    uint32_t type_sampled_image_cube = 0;
    uint32_t type_sampled_image_3d = 0;
    uint32_t type_ptr_uc_sampler = 0;
    uint32_t type_ptr_uc_image = 0;
    std::unordered_map<uint32_t, std::string> input_names;
    // When set, destination writes become cond ? value : old.
    uint32_t active_predicate = 0;
    std::unordered_map<uint32_t, uint32_t> variables;
    std::vector<uint32_t> private_variables;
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
        if (reg_class == RegClass::Input ||
            reg_class == RegClass::TextureInput ||
            reg_class == RegClass::PositionInput) {
            pointer_type = type_ptr_input;
            storage = kStorageClassInput;
            interface = true;
        } else if (reg_class == RegClass::AttributeOutput ||
                   reg_class == RegClass::PositionOutput ||
                   reg_class == RegClass::ColorOutput ||
                   reg_class == RegClass::TexcrdOutput) {
            pointer_type = type_ptr_output;
            storage = kStorageClassOutput;
            interface = true;
        } else if (reg_class == RegClass::Sampler) {
            pointer_type = type_ptr_uc_sampler;
            storage = kStorageClassUniformConstant;
        } else if (reg_class == RegClass::TextureImage) {
            pointer_type = type_ptr_uc_image;
            storage = kStorageClassUniformConstant;
        }
        const uint32_t variable = builder.Id();
        builder.Emit(kOpVariable, {pointer_type, variable, storage});
        if (reg_class == RegClass::Input ||
            reg_class == RegClass::AttributeOutput ||
            reg_class == RegClass::ColorOutput) {
            builder.Emit(kOpDecorate, {variable, kDecorationLocation, reg});
        } else if (reg_class == RegClass::TextureInput ||
                   reg_class == RegClass::TexcrdOutput) {
            builder.Emit(kOpDecorate, {variable, kDecorationLocation, 8 + reg});
        } else if (reg_class == RegClass::Sampler) {
            builder.Emit(kOpDecorate, {variable, kDecorationDescriptorSet, 1});
            builder.Emit(kOpDecorate, {variable, kDecorationBinding, 4 + reg});
        } else if (reg_class == RegClass::TextureImage) {
            builder.Emit(kOpDecorate, {variable, kDecorationDescriptorSet, 1});
            builder.Emit(kOpDecorate, {variable, kDecorationBinding, 8 + reg});
        } else if (reg_class == RegClass::PositionInput) {
            if (!pixel_stage) {
                return Fail("vPos is only valid in a pixel shader");
            }
            if (reg != 0) {
                return Fail("only vPos (misc register 0) is supported");
            }
            builder.Emit(kOpDecorate,
                         {variable, kDecorationBuiltIn, kBuiltInFragCoord});
        } else if (reg_class == RegClass::PositionOutput) {
            if (pixel_stage) {
                return Fail("a pixel shader cannot write the position output");
            }
            if (reg != 0) return Fail("only oPos (rasterizer output 0) is supported");
            builder.Emit(kOpDecorate, {variable, kDecorationBuiltIn, kBuiltInPosition});
        }
        if (interface) interface_ids.push_back(variable);
        std::string name;
        if (reg_class == RegClass::Sampler) {
            name = "s" + std::to_string(reg);
        } else if (reg_class == RegClass::TextureImage) {
            name = "t" + std::to_string(reg);
        } else if (reg_class == RegClass::TextureInput ||
                   reg_class == RegClass::TexcrdOutput) {
            name = "TEXCOORD" + std::to_string(reg);
        } else if (reg_class == RegClass::ColorOutput ||
                   reg_class == RegClass::AttributeOutput) {
            name = "COLOR" + std::to_string(reg);
        } else if (reg_class == RegClass::Input) {
            const auto found_name = input_names.find(reg);
            name = found_name != input_names.end() ? found_name->second
                                                   : "TEXCOORD" + std::to_string(reg);
        }
        if (!name.empty()) EmitName(variable, name);
        if (storage == kStorageClassPrivate) private_variables.push_back(variable);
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

    uint32_t Extract(uint32_t value, uint32_t component,
                     uint32_t result_type = 0) {
        const uint32_t result = builder.Id();
        builder.Emit(kOpCompositeExtract,
                     {result_type != 0 ? result_type : type_float, result,
                      value, component});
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

    void EmitName(uint32_t id, const std::string& name) {
        std::vector<uint32_t> operands = {id};
        uint32_t word = 0;
        uint32_t shift = 0;
        for (const char ch : name) {
            word |= static_cast<uint32_t>(static_cast<uint8_t>(ch)) << shift;
            shift += 8;
            if (shift == 32) {
                operands.push_back(word);
                word = 0;
                shift = 0;
            }
        }
        // Always terminate the name: when the length is a multiple of four
        // `word` is zero here.
        operands.push_back(word);
        builder.EmitVector(kOpName, operands);
    }

    uint32_t LoadTyped(uint32_t type, uint32_t variable) {
        const uint32_t value = builder.Id();
        builder.Emit(kOpLoad, {type, value, variable});
        return value;
    }

    // Int constants must live in the globals section, so this is only called
    // from the first pass.
    uint32_t IntConstant(uint32_t value) {
        const auto found = int_constants.find(value);
        if (found != int_constants.end()) return found->second;
        const uint32_t id = builder.Id();
        builder.Emit(kOpConstant, {type_int, id, value});
        int_constants[value] = id;
        return id;
    }

    uint32_t ExtInst(uint32_t instruction,
                     const std::vector<uint32_t>& operands,
                     uint32_t result_type = 0) {
        std::vector<uint32_t> params = {result_type != 0 ? result_type : type_vec4,
                                        builder.Id(), ext_inst_set,
                                        instruction};
        params.insert(params.end(), operands.begin(), operands.end());
        const uint32_t result = params[1];
        builder.EmitVector(kOpExtInst, params);
        return result;
    }

    // Image descriptor variable for texture register `reg` with the given
    // dcl dimension (2 2D, 3 cube, 4 volume).
    uint32_t TextureImageVariable(uint32_t reg, uint32_t dimension, bool* ok) {
        const uint32_t key = Key(RegClass::TextureImage, reg);
        const auto found = variables.find(key);
        if (found != variables.end()) {
            *ok = true;
            return found->second;
        }
        const uint32_t pointer_type = dimension == 3
                                          ? type_ptr_uc_cube
                                          : (dimension == 4 ? type_ptr_uc_3d
                                                            : type_ptr_uc_image);
        const uint32_t variable = builder.Id();
        builder.Emit(kOpVariable,
                     {pointer_type, variable, kStorageClassUniformConstant});
        builder.Emit(kOpDecorate, {variable, kDecorationDescriptorSet, 1});
        builder.Emit(kOpDecorate, {variable, kDecorationBinding, 8 + reg});
        EmitName(variable, "t" + std::to_string(reg));
        variables[key] = variable;
        *ok = true;
        return variable;
    }

    bool LoadOperand(const Operand& operand, uint32_t* value) {
        bool ok = false;
        if (operand.relative) {
            // c[a0.x + N]: index the mirrored constant array dynamically.
            if (operand.reg_class != RegClass::Constant) {
                return Fail("relative addressing is only supported for constants");
            }
            const uint32_t address_variable = Variable(RegClass::Unknown, 0, &ok);
            if (!ok) return Fail("address register variable failure");
            const uint32_t address = Load(address_variable);
            // SM3 encodes the address register as an extra operand whose
            // swizzle selects the component; older encodings use bits 11-12.
            const uint32_t address_component =
                operand.has_address_token
                    ? (operand.address_token >> 16) & 0x3u
                    : operand.address_component;
            const uint32_t component = Extract(address, address_component);
            const uint32_t index = builder.Id();
            builder.Emit(kOpConvertFToS, {type_int, index, component});
            const uint32_t base = IntConstant(operand.reg);
            const uint32_t sum = builder.Id();
            builder.Emit(kOpIAdd, {type_int, sum, index, base});
            const uint32_t element = builder.Id();
            builder.Emit(kOpAccessChain,
                         {type_ptr_private, element, constant_array, sum});
            const uint32_t loaded_value = builder.Id();
            builder.Emit(kOpLoad, {type_vec4, loaded_value, element});
            *value = Swizzle(loaded_value, operand.swizzle);
            return true;
        }
        const uint32_t variable = Variable(operand.reg_class, operand.reg, &ok);
        if (!ok) return false;
        if (operand.modifier_unsupported) {
            return Fail("unsupported source modifier");
        }
        uint32_t loaded = Swizzle(Load(variable), operand.swizzle);
        if (operand.abs) {
            loaded = ExtInst(4, {loaded});  // GLSL.std.450 FAbs
        }
        if (operand.divide_z || operand.divide_w) {
            // Projective divide by z or w before sampling.
            const uint32_t divisor =
                Extract(loaded, operand.divide_z ? 2u : 3u);
            const uint32_t divisor_vec = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {type_vec4, divisor_vec, divisor, divisor, divisor,
                          divisor});
            const uint32_t divided = builder.Id();
            builder.EmitVector(kOpFDiv,
                               {type_vec4, divided, loaded, divisor_vec});
            loaded = divided;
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
        if (active_predicate != 0) {
            // OpSelect with a vector result needs a matching boolean vector.
            const uint32_t current = Load(variable);
            const uint32_t condition = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {type_bvec4, condition, active_predicate,
                          active_predicate, active_predicate, active_predicate});
            const uint32_t selected = builder.Id();
            builder.Emit(kOpSelect, {type_vec4, selected, condition, value,
                                     current});
            value = selected;
        }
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
    // Shader model 2 and 3 share the token encoding; unsupported SM3-only
    // opcodes fail closed in the instruction handlers.
    if (shader_type != (pixel_stage ? 0xFFFFu : 0xFFFEu) ||
        (major_version != 2 && major_version != 3)) {
        result.error = pixel_stage ? "not a ps_2_0/ps_3_0 shader"
                                   : "not a vs_2_0/vs_3_0 shader";
        return result;
    }

    struct IfBlock {
        uint32_t merge = 0;
        uint32_t then_label = 0;
        uint32_t else_label = 0;
        bool has_else = false;
    };
    struct RepBlock {
        uint32_t counter = 0;
        uint32_t header = 0;
        uint32_t body = 0;
        uint32_t continue_label = 0;
        uint32_t merge = 0;
    };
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
    emitter.type_vec2 = builder.Id();
    builder.Emit(kOpTypeVector, {emitter.type_vec2, emitter.type_float, 2});
    emitter.type_bool = builder.Id();
    builder.Emit(kOpTypeBool, {emitter.type_bool});
    emitter.type_bvec4 = builder.Id();
    builder.Emit(kOpTypeVector, {emitter.type_bvec4, emitter.type_bool, 4});
    emitter.type_ptr_private = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_private, kStorageClassPrivate,
                                  emitter.type_vec4});
    emitter.type_ptr_input = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_input, kStorageClassInput,
                                  emitter.type_vec4});
    emitter.type_ptr_output = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_output, kStorageClassOutput,
                                  emitter.type_vec4});
    emitter.type_int = builder.Id();
    builder.Emit(kOpTypeInt, {emitter.type_int, 32, 1});
    const uint32_t constant_count = builder.Id();
    builder.Emit(kOpConstant, {emitter.type_int, constant_count, 256});
    emitter.type_constant_array = builder.Id();
    builder.Emit(kOpTypeArray,
                 {emitter.type_constant_array, emitter.type_vec4, constant_count});
    emitter.type_ptr_constant_array = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_constant_array,
                                  kStorageClassPrivate,
                                  emitter.type_constant_array});
    emitter.constant_array = builder.Id();
    builder.Emit(kOpVariable, {emitter.type_ptr_constant_array,
                               emitter.constant_array, kStorageClassPrivate});
    emitter.type_sampler = builder.Id();
    builder.Emit(kOpTypeSampler, {emitter.type_sampler});
    emitter.type_image = builder.Id();
    // OpTypeImage: sampled type, Dim 2D, Depth 0, Arrayed 0, MS 0, Sampled 1,
    // Format Unknown.
    builder.Emit(kOpTypeImage, {emitter.type_image, emitter.type_float, 1u, 0u,
                                0u, 0u, 1u, 0u});
    emitter.type_vec3 = builder.Id();
    builder.Emit(kOpTypeVector, {emitter.type_vec3, emitter.type_float, 3});
    emitter.type_image_cube = builder.Id();
    // OpTypeImage: sampled type, Dim Cube, Depth 0, Arrayed 0, MS 0, Sampled 1,
    // Format Unknown.
    builder.Emit(kOpTypeImage, {emitter.type_image_cube, emitter.type_float, 3u,
                                0u, 0u, 0u, 1u, 0u});
    emitter.type_image_3d = builder.Id();
    builder.Emit(kOpTypeImage, {emitter.type_image_3d, emitter.type_float, 2u,
                                0u, 0u, 0u, 1u, 0u});
    emitter.type_sampled_image = builder.Id();
    builder.Emit(kOpTypeSampledImage,
                 {emitter.type_sampled_image, emitter.type_image});
    emitter.type_sampled_image_cube = builder.Id();
    builder.Emit(kOpTypeSampledImage,
                 {emitter.type_sampled_image_cube, emitter.type_image_cube});
    emitter.type_sampled_image_3d = builder.Id();
    builder.Emit(kOpTypeSampledImage,
                 {emitter.type_sampled_image_3d, emitter.type_image_3d});
    emitter.type_ptr_uc_sampler = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_uc_sampler,
                                  kStorageClassUniformConstant,
                                  emitter.type_sampler});
    emitter.type_ptr_uc_image = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_uc_image,
                                  kStorageClassUniformConstant,
                                  emitter.type_image});
    emitter.type_ptr_uc_cube = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_uc_cube,
                                  kStorageClassUniformConstant,
                                  emitter.type_image_cube});
    emitter.type_ptr_uc_3d = builder.Id();
    builder.Emit(kOpTypePointer, {emitter.type_ptr_uc_3d,
                                  kStorageClassUniformConstant,
                                  emitter.type_image_3d});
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

    // Pass 0: collect the declaration semantics so input variables can be
    // named like the captured input layout (POSITION, TEXCOORDn, COLORn).
    {
        size_t d = 1;
        while (d < words.size()) {
            const uint32_t token = words[d];
            const uint32_t opcode = token & 0xFFFFu;
            if (opcode == kOpcodeEnd) break;
            if (opcode == kOpcodeComment) {
                d += 1 + ((token >> 16) & 0x7FFFu);
                continue;
            }
            const uint32_t length = (token >> 24) & 0xFu;
            const uint32_t* params = words.data() + d + 1;
            if (opcode == kOpcodeDcl && length >= 2) {
                const uint32_t usage = params[0] & 0xFu;
                const uint32_t index = (params[0] >> 16) & 0xFu;
                const Operand reg = DecodeOperand(params[1], true, pixel_stage);
                std::string name;
                switch (usage) {
                case 0: name = "POSITION"; break;
                case 3: name = "NORMAL"; break;
                case 5: name = "TEXCOORD"; break;
                case 6: name = "TANGENT"; break;
                case 10: name = "COLOR"; break;
                default: name = "TEXCOORD"; break;
                }
                if (usage != 0 || index != 0) {
                    name += std::to_string(index);
                }
                emitter.input_names[reg.reg] = name;
            }
            d += 1 + length;
        }
    }

    // Pass 1 over the token stream: declare every register variable in the
    // globals section and materialize def constants. Nothing is executed yet.
    std::unordered_map<uint32_t, uint32_t> def_values;
    std::unordered_map<uint32_t, uint32_t> defb_values;
    std::unordered_map<uint32_t, uint32_t> defi_values;
    std::vector<uint32_t> rep_counter_vars;
    std::vector<uint32_t> loop_counter_vars;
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
        if (opcode == kOpcodeLoop) {
            loop_counter_vars.push_back(builder.Id());
            builder.Emit(kOpVariable,
                         {emitter.type_ptr_private, loop_counter_vars.back(),
                          kStorageClassPrivate});
            if (length >= 2) {
                bool ok = false;
                const Operand counter = DecodeOperand(params[1], false, pixel_stage);
                emitter.Variable(counter.reg_class, counter.reg, &ok);
                const Operand address = DecodeOperand(params[0], true, pixel_stage);
                emitter.Variable(address.reg_class, address.reg, &ok);
            }
        } else if (opcode == kOpcodeRep) {
            rep_counter_vars.push_back(builder.Id());
            builder.Emit(kOpVariable,
                         {emitter.type_ptr_private, rep_counter_vars.back(),
                          kStorageClassPrivate});
            if (length >= 1) {
                const Operand source =
                    DecodeOperand(params[0], false, pixel_stage);
                bool ok = false;
                emitter.Variable(source.reg_class, source.reg, &ok);
            }
        } else if (opcode == kOpcodeDefi) {
            // defi iN, x[, y[, z[, w]]]
            if (length < 2 || length > 5) {
                result.error = "defi has an unexpected length";
                return result;
            }
            const Operand dest = DecodeOperand(params[0], true, pixel_stage);
            bool ok = false;
            emitter.Variable(dest.reg_class, dest.reg, &ok);
            uint32_t components[4] = {};
            for (int c = 0; c < 4; ++c) {
                const float value =
                    c + 1 < static_cast<int>(length)
                        ? static_cast<float>(static_cast<int32_t>(params[1 + c]))
                        : 0.0f;
                uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                components[c] = builder.Id();
                builder.Emit(kOpConstant,
                             {emitter.type_float, components[c], bits});
            }
            const uint32_t vector = builder.Id();
            builder.Emit(kOpConstantComposite,
                         {emitter.type_vec4, vector, components[0],
                          components[1], components[2], components[3]});
            defi_values[dest.reg] = vector;
        } else if (opcode == kOpcodeDefb) {
            if (length != 2) {
                result.error = "defb has an unexpected length";
                return result;
            }
            const Operand dest = DecodeOperand(params[0], true, pixel_stage);
            bool ok = false;
            emitter.Variable(dest.reg_class, dest.reg, &ok);
            const float value = params[1] != 0 ? 1.0f : 0.0f;
            const uint32_t scalar = builder.Id();
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            builder.Emit(kOpConstant, {emitter.type_float, scalar, bits});
            const uint32_t vector = builder.Id();
            builder.Emit(kOpConstantComposite,
                         {emitter.type_vec4, vector, scalar, scalar, scalar,
                          scalar});
            defb_values[dest.reg] = vector;
        } else if (opcode == kOpcodeDef) {
            if (length != 5) {
                result.error = "def has an unexpected length";
                return result;
            }
            const Operand dest = DecodeOperand(params[0], true, pixel_stage);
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
            // The mirrored array index constant must be global as well.
            emitter.IntConstant(dest.reg);
        } else if (opcode == kOpcodeDcl) {
            if (length >= 2) {
                const Operand reg = DecodeOperand(params[1], true, pixel_stage);
                if (reg.reg_class == RegClass::Sampler) {
                    // The texture type is in the declaration token (2 2D,
                    // 3 cube, 4 volume).
                    emitter.sampler_dimensions[reg.reg] = (params[0] >> 27) & 0xFu;
                }
                bool ok = false;
                emitter.Variable(reg.reg_class, reg.reg, &ok);
            }
        } else if (opcode != kOpcodeNop && opcode != kOpcodeCall &&
                   opcode != kOpcodeLabel && opcode != kOpcodeRet) {
            uint32_t cursor = 0;
            for (uint32_t op = 0; op < length; ++op) {
                const Operand operand =
                    DecodeOperand(params[cursor++], op == 0, pixel_stage);
                bool ok = false;
                emitter.Variable(operand.reg_class, operand.reg, &ok);
                if (operand.relative) {
                    // The address register is referenced from the function body.
                    emitter.Variable(RegClass::Unknown, 0, &ok);
                    if (cursor < length) {
                        ++cursor;  // the address register token
                    }
                }
                if (operand.relative || operand.reg_class == RegClass::Constant) {
                    emitter.IntConstant(operand.reg);
                }
            }
            // texld also references the sampler and texture descriptor
            // variables, which must be declared before the function.
            if ((opcode == kOpcodeTex || opcode == kOpcodeTexldd ||
                 opcode == kOpcodeTexldl) &&
                length >= 3) {
                bool ok = false;
                const Operand sampler = DecodeOperand(params[2], false, pixel_stage);
                const Operand texture = DecodeOperand(params[1], false, pixel_stage);
                // In a pixel shader the coordinate register is the texture
                // stage; in a vertex shader the sampler's stage selects it.
                const uint32_t image_reg =
                    texture.reg_class == RegClass::TextureInput ? texture.reg
                                                               : sampler.reg;
                const auto dimension_entry =
                    emitter.sampler_dimensions.find(sampler.reg);
                const uint32_t dimension =
                    dimension_entry != emitter.sampler_dimensions.end()
                        ? dimension_entry->second
                        : 2u;
                emitter.Variable(RegClass::Sampler, sampler.reg, &ok);
                emitter.TextureImageVariable(image_reg, dimension, &ok);
            }
            // m4x4 reads four consecutive constant registers.
            if (opcode == kOpcodeM4x4 && length >= 3) {
                const Operand matrix = DecodeOperand(params[2], false, pixel_stage);
                if (matrix.reg_class == RegClass::Constant) {
                    for (uint32_t row = 0; row < 4; ++row) {
                        bool ok = false;
                        emitter.Variable(RegClass::Constant, matrix.reg + row, &ok);
                    }
                }
            }
        }
        i += 1 + length;
    }
    if (!saw_end) {
        result.error = "shader token stream has no end token";
        return result;
    }

    // Split the token stream into sections: the main body plus one function per
    // label. Registers are shared globals, so a label body can be a separate
    // SPIR-V function invoked with OpFunctionCall.
    struct Section {
        size_t begin = 0;
        size_t end = 0;
        uint32_t label_reg = 0;
        uint32_t function = 0;
    };
    Section main_section;
    main_section.begin = 1;
    std::vector<Section> label_sections;
    std::unordered_map<uint32_t, uint32_t> label_functions;
    {
        size_t position = 1;
        Section* current = &main_section;
        while (position < words.size()) {
            const uint32_t token = words[position];
            const uint32_t opcode = token & 0xFFFFu;
            if (opcode == kOpcodeEnd) break;
            if (opcode == kOpcodeComment) {
                position += 1 + ((token >> 16) & 0x7FFFu);
                continue;
            }
            const uint32_t length = (token >> 24) & 0xFu;
            if (opcode == kOpcodeLabel && length >= 1) {
                current->end = position;
                Section section;
                section.begin = position;
                section.label_reg = words[position + 1] & 0x7FFu;
                section.function = builder.Id();
                label_functions[section.label_reg] = section.function;
                label_sections.push_back(section);
                current = &label_sections.back();
            }
            position += 1 + length;
        }
        current->end = position;
    }
    main_section.function = builder.Id();
    emitter.main_function = main_section.function;
    std::unordered_set<uint32_t> emitted_functions;

    const auto emit_function = [&](const Section& section) -> bool {
        std::vector<IfBlock> if_stack;
        std::vector<RepBlock> rep_stack;
        size_t rep_counter_index = 0;
        size_t loop_counter_index = 0;
        std::vector<uint32_t> loop_address_vars;
        builder.Emit(kOpFunction, {emitter.type_void, section.function, 0u,
                                   emitter.type_function});
        builder.Emit(kOpLabel, {builder.Id()});
        // Zero-initialize private registers so a read before a write is defined.
        for (const uint32_t variable : emitter.private_variables) {
            emitter.Store(variable, emitter.zero_vec4);
        }
        size_t i = section.begin;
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
        emitter.active_predicate = 0;
        const bool predicated = (token & 0x10000000u) != 0;
        if (predicated) {
            // The predicate register token follows the operands and is not
            // counted in the instruction length.
            if (i + length + 1 > section.end) {
                result.error = "predicated instruction is missing its predicate";
                return false;
            }
            const Operand predicate =
                DecodeOperand(words[i + length + 1], false, pixel_stage);
            if (predicate.reg_class != RegClass::Predicate) {
                result.error =
                    "predicated instruction has a non-predicate operand";
                return false;
            }
            bool ok = false;
            const uint32_t variable =
                emitter.Variable(RegClass::Predicate, predicate.reg, &ok);
            if (!ok) {
                result.error = "predicate variable failure";
                return false;
            }
            const uint32_t loaded = emitter.Load(variable);
            const uint32_t nonzero = builder.Id();
            builder.Emit(kOpFOrdNotEqual,
                         {emitter.type_bvec4, nonzero, loaded, emitter.zero_vec4});
            uint32_t any = builder.Id();
            builder.Emit(kOpAny, {emitter.type_bool, any, nonzero});
            if (predicate.negate) {
                const uint32_t negated = builder.Id();
                builder.Emit(kOpLogicalNot, {emitter.type_bool, negated, any});
                any = negated;
            }
            emitter.active_predicate = any;
            // The predicate token is extra: consume it so the next instruction
            // starts after it.
            ++i;
        }
        if (opcode == kOpcodeNop || opcode == kOpcodeDcl ||
            opcode == kOpcodeLabel) {
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeRet) {
            // End this function; later tokens in the section are unreachable
            // but still need a block.
            builder.Emit(kOpReturn, {});
            builder.Emit(kOpLabel, {builder.Id()});
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeCallnz) {
            if (length != 2) {
                result.error = "callnz has an unexpected length";
                return false;
            }
            const Operand target = DecodeOperand(params[0], false, pixel_stage);
            const auto found = label_functions.find(target.reg);
            if (found == label_functions.end()) {
                result.error = "callnz to an undefined label";
                return false;
            }
            if (emitted_functions.find(found->second) == emitted_functions.end()) {
                result.error = "callnz to a label that is not emitted yet";
                return false;
            }
            uint32_t condition_value = 0;
            if (!emitter.LoadOperand(DecodeOperand(params[1], false, pixel_stage),
                                     &condition_value)) {
                result.error = emitter.error.empty() ? "callnz condition failure"
                                                     : emitter.error;
                return false;
            }
            const uint32_t nonzero = builder.Id();
            builder.Emit(kOpFOrdNotEqual,
                         {emitter.type_bvec4, nonzero, condition_value,
                          emitter.zero_vec4});
            const uint32_t any = builder.Id();
            builder.Emit(kOpAny, {emitter.type_bool, any, nonzero});
            const uint32_t call_block = builder.Id();
            const uint32_t merge_block = builder.Id();
            builder.Emit(kOpSelectionMerge, {merge_block, 0u});
            builder.Emit(kOpBranchConditional, {any, call_block, merge_block});
            builder.Emit(kOpLabel, {call_block});
            const uint32_t call_result = builder.Id();
            builder.Emit(kOpFunctionCall,
                         {emitter.type_void, call_result, found->second});
            builder.Emit(kOpBranch, {merge_block});
            builder.Emit(kOpLabel, {merge_block});
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeCall) {
            if (length < 1) {
                result.error = "call has an unexpected length";
                return false;
            }
            const Operand target = DecodeOperand(params[0], false, pixel_stage);
            const auto found = label_functions.find(target.reg);
            if (found == label_functions.end()) {
                result.error = "call to an undefined label";
                return false;
            }
            if (emitted_functions.find(found->second) ==
                emitted_functions.end()) {
                result.error = "call to a label that is not emitted yet";
                return false;
            }
            const uint32_t call_result = builder.Id();
            builder.Emit(kOpFunctionCall,
                         {emitter.type_void, call_result, found->second});
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeLoop || opcode == kOpcodeEndloop) {
            if (opcode == kOpcodeLoop) {
                if (length != 2 || loop_counter_index >= loop_counter_vars.size()) {
                    result.error = "loop has an unexpected length";
                    return false;
                }
                const Operand counter_operand =
                    DecodeOperand(params[1], false, pixel_stage);
                const Operand address_operand =
                    DecodeOperand(params[0], true, pixel_stage);
                uint32_t initial = 0;
                if (!emitter.LoadOperand(counter_operand, &initial)) {
                    result.error = emitter.error.empty()
                                       ? "loop counter load failure"
                                       : emitter.error;
                    return false;
                }
                bool ok = false;
                const uint32_t address_variable =
                    emitter.Variable(address_operand.reg_class,
                                     address_operand.reg, &ok);
                RepBlock block;
                block.counter = loop_counter_vars[loop_counter_index++];
                block.header = builder.Id();
                block.body = builder.Id();
                block.continue_label = builder.Id();
                block.merge = builder.Id();
                builder.Emit(kOpStore, {block.counter, initial});
                builder.Emit(kOpStore, {address_variable, emitter.zero_vec4});
                builder.Emit(kOpBranch, {block.header});
                builder.Emit(kOpLabel, {block.header});
                const uint32_t counter_value = builder.Id();
                builder.Emit(kOpLoad,
                             {emitter.type_vec4, counter_value, block.counter});
                const uint32_t positive = builder.Id();
                builder.Emit(kOpFOrdGreaterThan,
                             {emitter.type_bvec4, positive, counter_value,
                              emitter.zero_vec4});
                const uint32_t any = builder.Id();
                builder.Emit(kOpAny, {emitter.type_bool, any, positive});
                builder.Emit(kOpLoopMerge, {block.merge, block.continue_label, 0u});
                builder.Emit(kOpBranchConditional, {any, block.body, block.merge});
                builder.Emit(kOpLabel, {block.body});
                rep_stack.push_back(block);
                loop_address_vars.push_back(address_variable);
            } else {
                if (rep_stack.empty() || loop_address_vars.empty()) {
                    result.error = "endloop without a matching loop";
                    return false;
                }
                const RepBlock block = rep_stack.back();
                rep_stack.pop_back();
                const uint32_t address_variable = loop_address_vars.back();
                loop_address_vars.pop_back();
                builder.Emit(kOpBranch, {block.continue_label});
                builder.Emit(kOpLabel, {block.continue_label});
                const uint32_t address_value = builder.Id();
                builder.Emit(kOpLoad,
                             {emitter.type_vec4, address_value, address_variable});
                const uint32_t incremented = builder.Id();
                builder.Emit(kOpFAdd,
                             {emitter.type_vec4, incremented, address_value,
                              emitter.one_vec4});
                builder.Emit(kOpStore, {address_variable, incremented});
                const uint32_t counter_value = builder.Id();
                builder.Emit(kOpLoad,
                             {emitter.type_vec4, counter_value, block.counter});
                const uint32_t decremented = builder.Id();
                builder.Emit(kOpFSub,
                             {emitter.type_vec4, decremented, counter_value,
                              emitter.one_vec4});
                builder.Emit(kOpStore, {block.counter, decremented});
                builder.Emit(kOpBranch, {block.header});
                builder.Emit(kOpLabel, {block.merge});
            }
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeRep || opcode == kOpcodeEndrep) {
            if (opcode == kOpcodeRep) {
                if (length != 1 || rep_counter_index >= rep_counter_vars.size()) {
                    result.error = "rep has an unexpected length";
                    return false;
                }
                const Operand source = DecodeOperand(params[0], false, pixel_stage);
                uint32_t initial = 0;
                if (!emitter.LoadOperand(source, &initial)) {
                    result.error = emitter.error.empty()
                                       ? "rep counter load failure"
                                       : emitter.error;
                    return false;
                }
                RepBlock block;
                block.counter = rep_counter_vars[rep_counter_index++];
                block.header = builder.Id();
                block.body = builder.Id();
                block.continue_label = builder.Id();
                block.merge = builder.Id();
                builder.Emit(kOpStore, {block.counter, initial});
                builder.Emit(kOpBranch, {block.header});
                builder.Emit(kOpLabel, {block.header});
                const uint32_t counter_value = builder.Id();
                builder.Emit(kOpLoad,
                             {emitter.type_vec4, counter_value, block.counter});
                const uint32_t positive = builder.Id();
                builder.Emit(kOpFOrdGreaterThan,
                             {emitter.type_bvec4, positive, counter_value,
                              emitter.zero_vec4});
                const uint32_t any = builder.Id();
                builder.Emit(kOpAny, {emitter.type_bool, any, positive});
                builder.Emit(kOpLoopMerge, {block.merge, block.continue_label, 0u});
                builder.Emit(kOpBranchConditional, {any, block.body, block.merge});
                builder.Emit(kOpLabel, {block.body});
                rep_stack.push_back(block);
            } else {
                if (rep_stack.empty()) {
                    result.error = "endrep without a matching rep";
                    return false;
                }
                const RepBlock block = rep_stack.back();
                rep_stack.pop_back();
                builder.Emit(kOpBranch, {block.continue_label});
                builder.Emit(kOpLabel, {block.continue_label});
                const uint32_t counter_value = builder.Id();
                builder.Emit(kOpLoad,
                             {emitter.type_vec4, counter_value, block.counter});
                const uint32_t decremented = builder.Id();
                builder.Emit(kOpFSub,
                             {emitter.type_vec4, decremented, counter_value,
                              emitter.one_vec4});
                builder.Emit(kOpStore, {block.counter, decremented});
                builder.Emit(kOpBranch, {block.header});
                builder.Emit(kOpLabel, {block.merge});
            }
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeBreakp) {
            if (rep_stack.empty()) {
                result.error = "breakp outside a rep loop";
                return false;
            }
            if (length != 1) {
                result.error = "breakp has an unexpected length";
                return false;
            }
            const Operand predicate = DecodeOperand(params[0], false, pixel_stage);
            bool ok = false;
            const uint32_t variable =
                emitter.Variable(RegClass::Predicate, predicate.reg, &ok);
            if (!ok) {
                result.error = "breakp predicate variable failure";
                return false;
            }
            const uint32_t loaded = emitter.Load(variable);
            const uint32_t nonzero = builder.Id();
            builder.Emit(kOpFOrdNotEqual,
                         {emitter.type_bvec4, nonzero, loaded, emitter.zero_vec4});
            uint32_t any = builder.Id();
            builder.Emit(kOpAny, {emitter.type_bool, any, nonzero});
            if (predicate.negate) {
                const uint32_t negated = builder.Id();
                builder.Emit(kOpLogicalNot, {emitter.type_bool, negated, any});
                any = negated;
            }
            const uint32_t break_block = builder.Id();
            const uint32_t merge_block = builder.Id();
            builder.Emit(kOpSelectionMerge, {merge_block, 0u});
            builder.Emit(kOpBranchConditional, {any, break_block, merge_block});
            builder.Emit(kOpLabel, {break_block});
            builder.Emit(kOpBranch, {rep_stack.back().merge});
            builder.Emit(kOpLabel, {merge_block});
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeBreakc) {
            if (rep_stack.empty()) {
                result.error = "breakc outside a rep loop";
                return false;
            }
            if (length != 2) {
                result.error = "breakc has an unexpected length";
                return false;
            }
            uint32_t left = 0;
            uint32_t right = 0;
            if (!emitter.LoadOperand(DecodeOperand(params[0], false, pixel_stage),
                                     &left) ||
                !emitter.LoadOperand(DecodeOperand(params[1], false, pixel_stage),
                                     &right)) {
                result.error = emitter.error.empty()
                                   ? "breakc operand failure"
                                   : emitter.error;
                return false;
            }
            uint32_t compare_op = 0;
            switch ((token >> 16) & 0x7u) {
            case 1: compare_op = kOpFOrdGreaterThan; break;
            case 2: compare_op = kOpFOrdEqual; break;
            case 3: compare_op = kOpFOrdGreaterThanEqual; break;
            case 4: compare_op = kOpFOrdLessThan; break;
            case 5: compare_op = kOpFOrdNotEqual; break;
            case 6: compare_op = kOpFOrdLessThanEqual; break;
            default:
                result.error = "breakc has an unsupported comparison";
                return false;
            }
            const uint32_t comparison = builder.Id();
            builder.Emit(compare_op,
                         {emitter.type_bvec4, comparison, left, right});
            const uint32_t any = builder.Id();
            builder.Emit(kOpAny, {emitter.type_bool, any, comparison});
            const uint32_t break_block = builder.Id();
            const uint32_t merge_block = builder.Id();
            builder.Emit(kOpSelectionMerge, {merge_block, 0u});
            builder.Emit(kOpBranchConditional, {any, break_block, merge_block});
            builder.Emit(kOpLabel, {break_block});
            builder.Emit(kOpBranch, {rep_stack.back().merge});
            builder.Emit(kOpLabel, {merge_block});
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeBreak) {
            // Leave the innermost loop and open a fresh block for the code
            // that follows (unreachable but structurally required).
            if (rep_stack.empty()) {
                result.error = "break outside a rep loop";
                return false;
            }
            builder.Emit(kOpBranch, {rep_stack.back().merge});
            const uint32_t after = builder.Id();
            builder.Emit(kOpLabel, {after});
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeIf || opcode == kOpcodeIfc ||
            opcode == kOpcodeElse || opcode == kOpcodeEndif) {
            const auto open_if = [&](uint32_t condition) {
                IfBlock block;
                block.merge = builder.Id();
                block.else_label = builder.Id();
                block.then_label = builder.Id();
                builder.Emit(kOpSelectionMerge, {block.merge, 0u});
                builder.Emit(kOpBranchConditional,
                             {condition, block.then_label, block.else_label});
                builder.Emit(kOpLabel, {block.then_label});
                if_stack.push_back(block);
            };
            if (opcode == kOpcodeIf) {
                if (length != 1) {
                    result.error = "if has an unexpected length";
                    return false;
                }
                const Operand condition_operand =
                    DecodeOperand(params[0], false, pixel_stage);
                uint32_t condition_value = 0;
                if (!emitter.LoadOperand(condition_operand, &condition_value)) {
                    result.error = emitter.error.empty()
                                       ? "if condition load failure"
                                       : emitter.error;
                    return false;
                }
                const uint32_t nonzero = builder.Id();
                builder.Emit(kOpFOrdNotEqual,
                             {emitter.type_bvec4, nonzero, condition_value,
                              emitter.zero_vec4});
                const uint32_t any = builder.Id();
                builder.Emit(kOpAny, {emitter.type_bool, any, nonzero});
                open_if(any);
            } else if (opcode == kOpcodeIfc) {
                if (length != 2) {
                    result.error = "ifc has an unexpected length";
                    return false;
                }
                uint32_t left = 0;
                uint32_t right = 0;
                if (!emitter.LoadOperand(DecodeOperand(params[0], false, pixel_stage),
                                         &left) ||
                    !emitter.LoadOperand(DecodeOperand(params[1], false, pixel_stage),
                                         &right)) {
                    result.error = emitter.error.empty()
                                       ? "ifc operand failure"
                                       : emitter.error;
                    return false;
                }
                uint32_t compare_op = 0;
                switch ((token >> 16) & 0x7u) {
                case 1: compare_op = kOpFOrdGreaterThan; break;
                case 2: compare_op = kOpFOrdEqual; break;
                case 3: compare_op = kOpFOrdGreaterThanEqual; break;
                case 4: compare_op = kOpFOrdLessThan; break;
                case 5: compare_op = kOpFOrdNotEqual; break;
                case 6: compare_op = kOpFOrdLessThanEqual; break;
                default:
                    result.error = "ifc has an unsupported comparison";
                    return false;
                }
                const uint32_t comparison = builder.Id();
                builder.Emit(compare_op,
                             {emitter.type_bvec4, comparison, left, right});
                const uint32_t any = builder.Id();
                builder.Emit(kOpAny, {emitter.type_bool, any, comparison});
                open_if(any);
            } else if (opcode == kOpcodeElse) {
                if (if_stack.empty()) {
                    result.error = "else without a matching if";
                    return false;
                }
                IfBlock& block = if_stack.back();
                builder.Emit(kOpBranch, {block.merge});
                builder.Emit(kOpLabel, {block.else_label});
                block.has_else = true;
            } else {
                if (if_stack.empty()) {
                    result.error = "endif without a matching if";
                    return false;
                }
                const IfBlock block = if_stack.back();
                if_stack.pop_back();
                if (!block.has_else) {
                    // The conditional branch references the else label, so it
                    // must exist even when the shader has no else; the then
                    // block is terminated first.
                    builder.Emit(kOpBranch, {block.merge});
                    builder.Emit(kOpLabel, {block.else_label});
                }
                builder.Emit(kOpBranch, {block.merge});
                builder.Emit(kOpLabel, {block.merge});
            }
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeDefi) {
            const Operand dest = DecodeOperand(params[0], true, pixel_stage);
            bool ok = false;
            const uint32_t variable =
                emitter.Variable(dest.reg_class, dest.reg, &ok);
            const auto found = defi_values.find(dest.reg);
            if (!ok || found == defi_values.end()) {
                result.error = "defi value was not materialized";
                return false;
            }
            emitter.Store(variable, found->second);
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeDefb) {
            const Operand dest = DecodeOperand(params[0], true, pixel_stage);
            bool ok = false;
            const uint32_t variable =
                emitter.Variable(dest.reg_class, dest.reg, &ok);
            const auto found = defb_values.find(dest.reg);
            if (!ok || found == defb_values.end()) {
                result.error = "defb value was not materialized";
                return false;
            }
            emitter.Store(variable, found->second);
            // Mirror into the dynamically indexable array for relative reads.
            {
                const uint32_t element = builder.Id();
                builder.Emit(kOpAccessChain,
                             {emitter.type_ptr_private, element,
                              emitter.constant_array,
                              emitter.IntConstant(dest.reg)});
                builder.Emit(kOpStore, {element, found->second});
            }
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeDef) {
            const Operand dest = DecodeOperand(params[0], true, pixel_stage);
            bool ok = false;
            const uint32_t variable =
                emitter.Variable(dest.reg_class, dest.reg, &ok);
            const auto found = def_values.find(dest.reg);
            if (!ok || found == def_values.end()) {
                result.error = "def constant was not materialized";
                return false;
            }
            emitter.Store(variable, found->second);
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeTex || opcode == kOpcodeTexldd ||
            opcode == kOpcodeTexldl) {
            // texld dest, coord (t#), sampler (s#)
            if ((opcode == kOpcodeTex && length != 3) ||
                (opcode == kOpcodeTexldd && length != 5) ||
                (opcode == kOpcodeTexldl && length != 3)) {
                result.error = "texture instruction has an unexpected length";
                return false;
            }
            const Operand dest = DecodeOperand(params[0], true, pixel_stage);
            const Operand coord = DecodeOperand(params[1], false, pixel_stage);
            const Operand samp = DecodeOperand(params[2], false, pixel_stage);
            uint32_t coordinate = 0;
            if (!emitter.LoadOperand(coord, &coordinate)) {
                result.error = emitter.error.empty()
                                   ? "texld coordinate load failure"
                                   : emitter.error;
                return false;
            }
            bool ok = false;
            const uint32_t sampler_var =
                emitter.Variable(RegClass::Sampler, samp.reg, &ok);
            const uint32_t image_reg =
                coord.reg_class == RegClass::TextureInput ? coord.reg : samp.reg;
            const auto dimension_entry =
                emitter.sampler_dimensions.find(samp.reg);
            const uint32_t dimension =
                dimension_entry != emitter.sampler_dimensions.end()
                    ? dimension_entry->second
                    : 2u;
            const uint32_t image_var =
                emitter.TextureImageVariable(image_reg, dimension, &ok);
            if (!ok) {
                result.error = "texld sampler or image variable failure";
                return false;
            }
            const uint32_t sampler_value =
                emitter.LoadTyped(emitter.type_sampler, sampler_var);
            const uint32_t image_type = dimension == 3
                                            ? emitter.type_image_cube
                                            : (dimension == 4
                                                   ? emitter.type_image_3d
                                                   : emitter.type_image);
            const uint32_t image_value =
                emitter.LoadTyped(image_type, image_var);
            const uint32_t sampled_type =
                dimension == 3
                    ? emitter.type_sampled_image_cube
                    : (dimension == 4 ? emitter.type_sampled_image_3d
                                      : emitter.type_sampled_image);
            const uint32_t sampled = builder.Id();
            builder.Emit(kOpSampledImage,
                         {sampled_type, sampled, image_value, sampler_value});
            const uint32_t coordinate_original = coordinate;
            if (dimension != 2) {
                // Cube and volume lookups take a three-component coordinate.
                const uint32_t coordinate3 = builder.Id();
                builder.Emit(kOpVectorShuffle,
                             {emitter.type_vec3, coordinate3, coordinate,
                              coordinate, 0u, 1u, 2u});
                coordinate = coordinate3;
            }
            const uint32_t sampled_color = builder.Id();
            if (coord.bias) {
                // texldb: the coordinate's w is the LOD bias.
                const uint32_t bias = emitter.Extract(coordinate, 3);
                builder.Emit(kOpImageSampleImplicitLod,
                             {emitter.type_vec4, sampled_color, sampled,
                              coordinate, 0x1u /* Bias */, bias});
                if (!emitter.StoreOperand(dest, sampled_color)) {
                    result.error = "texldb store failure";
                    return false;
                }
                ++result.instruction_count;
                i += 1 + length;
                continue;
            }
            if (opcode == kOpcodeTexldd) {
                // texldd dest, coord, sampler, ddx, ddy
                uint32_t ddx = 0;
                uint32_t ddy = 0;
                if (!emitter.LoadOperand(DecodeOperand(params[3], false, pixel_stage), &ddx) ||
                    !emitter.LoadOperand(DecodeOperand(params[4], false, pixel_stage), &ddy)) {
                    result.error = emitter.error.empty()
                                       ? "texldd derivative load failure"
                                       : emitter.error;
                    return false;
                }
                // Gradients match the coordinate dimension: vec2 for 2D
                // images, vec3 for cube and volume images.
                const auto to_gradient = [&](uint32_t value) {
                    if (dimension != 2) {
                        const uint32_t vec = builder.Id();
                        builder.Emit(kOpVectorShuffle,
                                     {emitter.type_vec3, vec, value, value, 0u,
                                      1u, 2u});
                        return vec;
                    }
                    const uint32_t x = emitter.Extract(value, 0);
                    const uint32_t y = emitter.Extract(value, 1);
                    const uint32_t vec = builder.Id();
                    builder.Emit(kOpCompositeConstruct,
                                 {emitter.type_vec2, vec, x, y});
                    return vec;
                };
                builder.Emit(kOpImageSampleExplicitLod,
                             {emitter.type_vec4, sampled_color, sampled,
                              coordinate, 0x4u /* Grad */, to_gradient(ddx),
                              to_gradient(ddy)});
            } else if (opcode == kOpcodeTexldl) {
                // texldl dest, coord, sampler: the LOD is coord.w of the
                // original four-component coordinate.
                const uint32_t lod = emitter.Extract(coordinate_original, 3);
                builder.Emit(kOpImageSampleExplicitLod,
                             {emitter.type_vec4, sampled_color, sampled,
                              coordinate, 0x2u /* Lod */, lod});
            } else {
                builder.Emit(kOpImageSampleImplicitLod,
                             {emitter.type_vec4, sampled_color, sampled, coordinate});
            }
            if (!emitter.StoreOperand(dest, sampled_color)) {
                result.error = emitter.error.empty() ? "texld store failure"
                                                     : emitter.error;
                return false;
            }
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeSincos) {
            // sincos dest, src[, c0, c1]: the two constants are the D3D
            // approximation coefficients and are not needed here.
            if (length != 2 && length != 4) {
                result.error = "sincos has an unexpected length";
                return false;
            }
            const Operand dest = DecodeOperand(params[0], true, pixel_stage);
            uint32_t source_value = 0;
            if (!emitter.LoadOperand(DecodeOperand(params[1], false, pixel_stage),
                                     &source_value)) {
                result.error = emitter.error.empty() ? "sincos operand failure"
                                                     : emitter.error;
                return false;
            }
            const uint32_t cos_value = emitter.ExtInst(14, {source_value});
            const uint32_t sin_value = emitter.ExtInst(13, {source_value});
            const uint32_t cx = emitter.Extract(cos_value, 0);
            const uint32_t sy = emitter.Extract(sin_value, 0);
            const uint32_t value = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, value, cx, sy, cx, sy});
            if (!emitter.StoreOperand(dest, value)) {
                result.error = emitter.error.empty() ? "sincos store failure"
                                                     : emitter.error;
                return false;
            }
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        if (opcode == kOpcodeTexkill) {
            // Discard when any coordinate component is negative. A single
            // structured selection keeps the control flow valid:
            //   OpSelectionMerge %merge None
            //   OpBranchConditional %any %kill %merge
            //   %kill: OpKill
            //   %merge: <rest>
            if (length != 1) {
                result.error = "texkill has an unexpected length";
                return false;
            }
            const Operand source = DecodeOperand(params[0], false, pixel_stage);
            uint32_t coordinate = 0;
            if (!emitter.LoadOperand(source, &coordinate)) {
                result.error = emitter.error.empty() ? "texkill operand failure"
                                                     : emitter.error;
                return false;
            }
            const uint32_t negative = builder.Id();
            builder.Emit(kOpFOrdLessThan,
                         {emitter.type_bvec4, negative, coordinate,
                          emitter.zero_vec4});
            const uint32_t any = builder.Id();
            builder.Emit(kOpAny, {emitter.type_bool, any, negative});
            const uint32_t kill_block = builder.Id();
            const uint32_t merge_block = builder.Id();
            builder.Emit(kOpSelectionMerge, {merge_block, 0u});
            builder.Emit(kOpBranchConditional, {any, kill_block, merge_block});
            builder.Emit(kOpLabel, {kill_block});
            builder.Emit(kOpKill, {});
            builder.Emit(kOpLabel, {merge_block});
            ++result.instruction_count;
            i += 1 + length;
            continue;
        }
        uint32_t source_count = 0;
        switch (opcode) {
        case kOpcodeMov: source_count = 1; break;
        case kOpcodeAdd:
        case kOpcodeMul:
        case kOpcodeDp3:
        case kOpcodeDp4:
        case kOpcodeSlt:
        case kOpcodeSge: source_count = 2; break;
        case kOpcodeMad:
        case kOpcodeLrp:
        case kOpcodeCmp:
        case kOpcodeDp2add: source_count = 3; break;
        case kOpcodeSetp: source_count = 2; break;
        case kOpcodeM4x4:
        case kOpcodeM4x3:
        case kOpcodeM3x4:
        case kOpcodeM3x3:
        case kOpcodeM3x2: source_count = 2; break;
        case kOpcodePow:
        case kOpcodeCrs:
        case kOpcodeDst: source_count = 2; break;
        case kOpcodeLit: source_count = 1; break;
        case kOpcodeAbs:
        case kOpcodeNrm:
        case kOpcodeDsx:
        case kOpcodeDsy:
        case kOpcodeExpp:
        case kOpcodeLogp:
        case kOpcodeSgn:
        case kOpcodeMova:
        case kOpcodeTexkill: source_count = 1; break;
        case kOpcodeMin:
        case kOpcodeMax: source_count = 2; break;
        case kOpcodeRcp:
        case kOpcodeRsq:
        case kOpcodeExp:
        case kOpcodeLog:
        case kOpcodeFrc: source_count = 1; break;
        default:
            result.error = "unsupported opcode " + std::to_string(opcode);
            return false;
        }
        uint32_t extra_tokens = 0;
        for (uint32_t s = 0; s < source_count; ++s) {
            uint32_t cursor = 1 + s + extra_tokens;
            if (cursor < length && (params[cursor] & 0x2000u) != 0) {
                ++extra_tokens;
            }
        }
        if (length != 1 + source_count + extra_tokens) {
            result.error = "instruction length does not match its operands opcode=" +
                           std::to_string(opcode) +
                           " length=" + std::to_string(length) +
                           " sources=" + std::to_string(source_count);
            return false;
        }
        const Operand dest = DecodeOperand(params[0], true, pixel_stage);
        std::array<uint32_t, 3> sources{};
        uint32_t source_cursor = 1;
        for (uint32_t s = 0; s < source_count; ++s) {
            Operand source = DecodeOperand(params[source_cursor++], false, pixel_stage);
            if (source.relative && source_cursor < length) {
                source.has_address_token = true;
                source.address_token = params[source_cursor++];
            }
            if (!emitter.LoadOperand(source, &sources[s])) {
                result.error = emitter.error.empty() ? "load operand failure"
                                                     : emitter.error;
                return false;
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
        } else if (opcode == kOpcodeDp3) {
            // Dot of xyz: zero the w component of both operands first.
            const uint32_t a = builder.Id();
            builder.Emit(kOpVectorShuffle,
                         {emitter.type_vec4, a, sources[0], emitter.zero_vec4,
                          0u, 1u, 2u, 3u});
            const uint32_t b = builder.Id();
            builder.Emit(kOpVectorShuffle,
                         {emitter.type_vec4, b, sources[1], emitter.zero_vec4,
                          0u, 1u, 2u, 3u});
            const uint32_t dot = builder.Id();
            builder.Emit(kOpDot, {emitter.type_float, dot, a, b});
            value = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, value, dot, dot, dot, dot});
        } else if (opcode == kOpcodeSlt || opcode == kOpcodeSge) {
            const uint32_t condition = builder.Id();
            builder.Emit(opcode == kOpcodeSlt ? kOpFOrdLessThan
                                             : kOpFOrdGreaterThanEqual,
                         {emitter.type_bvec4, condition, sources[0], sources[1]});
            value = builder.Id();
            builder.Emit(kOpSelect,
                         {emitter.type_vec4, value, condition, emitter.one_vec4,
                          emitter.zero_vec4});
        } else if (opcode == kOpcodeLrp) {
            // a * b + (1 - a) * c = a * (b - c) + c
            const uint32_t difference = builder.Id();
            builder.Emit(kOpFSub,
                         {emitter.type_vec4, difference, sources[1], sources[2]});
            const uint32_t scaled = builder.Id();
            builder.Emit(kOpFMul, {emitter.type_vec4, scaled, sources[0], difference});
            value = builder.Id();
            builder.Emit(kOpFAdd, {emitter.type_vec4, value, scaled, sources[2]});
        } else if (opcode >= kOpcodeM4x4 && opcode <= kOpcodeM3x2) {
            // Matrix macros (M4x4, M4x3, M3x4, M3x3, M3x2): dest row i is the
            // dot of the first M source components with c[base + i].
            constexpr uint32_t kSourceComponents[5] = {4, 4, 3, 3, 3};
            constexpr uint32_t kDestRows[5] = {4, 3, 4, 3, 2};
            const uint32_t variant = opcode - kOpcodeM4x4;
            const uint32_t components = kSourceComponents[variant];
            const uint32_t dest_rows = kDestRows[variant];
            const Operand matrix = DecodeOperand(params[2], false, pixel_stage);
            if (matrix.reg_class != RegClass::Constant) {
                result.error = "matrix operand is not a constant register";
                return false;
            }
            // Source with components beyond M zeroed, for the dot product.
            const uint32_t source = builder.Id();
            builder.Emit(kOpVectorShuffle,
                         {emitter.type_vec4, source, sources[0],
                          emitter.zero_vec4, 0u, components > 1 ? 1u : 0u,
                          components > 2 ? 2u : 0u, components > 3 ? 3u : 0u});
            std::array<uint32_t, 4> rows{};
            for (uint32_t row = 0; row < dest_rows; ++row) {
                bool ok = false;
                const uint32_t variable =
                    emitter.Variable(RegClass::Constant, matrix.reg + row, &ok);
                if (!ok) {
                    result.error = "matrix row variable failure";
                    return false;
                }
                const uint32_t row_value = emitter.Load(variable);
                const uint32_t masked = builder.Id();
                builder.Emit(kOpVectorShuffle,
                             {emitter.type_vec4, masked, row_value,
                              emitter.zero_vec4, 0u,
                              components > 1 ? 1u : 0u,
                              components > 2 ? 2u : 0u,
                              components > 3 ? 3u : 0u});
                rows[row] = builder.Id();
                builder.Emit(kOpDot,
                             {emitter.type_float, rows[row], source, masked});
            }
            for (uint32_t row = dest_rows; row < 4; ++row) rows[row] = emitter.zero_float;
            value = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, value, rows[0], rows[1], rows[2],
                          rows[3]});
        } else if (opcode == kOpcodeSetp) {
            // setp_comp pN, src0, src1
            uint32_t compare_op = 0;
            switch ((token >> 16) & 0x7u) {
            case 1: compare_op = kOpFOrdGreaterThan; break;
            case 2: compare_op = kOpFOrdEqual; break;
            case 3: compare_op = kOpFOrdGreaterThanEqual; break;
            case 4: compare_op = kOpFOrdLessThan; break;
            case 5: compare_op = kOpFOrdNotEqual; break;
            case 6: compare_op = kOpFOrdLessThanEqual; break;
            default:
                result.error = "setp has an unsupported comparison";
                return false;
            }
            const uint32_t condition = builder.Id();
            builder.Emit(compare_op,
                         {emitter.type_bvec4, condition, sources[0], sources[1]});
            value = builder.Id();
            builder.Emit(kOpSelect,
                         {emitter.type_vec4, value, condition, emitter.one_vec4,
                          emitter.zero_vec4});
        } else if (opcode == kOpcodeCmp) {
            // dest = (src0 >= 0) ? src1 : src2
            const uint32_t condition = builder.Id();
            builder.Emit(kOpFOrdGreaterThanEqual,
                         {emitter.type_bvec4, condition, sources[0],
                          emitter.zero_vec4});
            value = builder.Id();
            builder.Emit(kOpSelect, {emitter.type_vec4, value, condition,
                                     sources[1], sources[2]});
        } else if (opcode == kOpcodeDp2add) {
            // dest = dot2(src0, src1) + src2
            const uint32_t a = builder.Id();
            builder.Emit(kOpVectorShuffle,
                         {emitter.type_vec4, a, sources[0], emitter.zero_vec4,
                          0u, 1u, 3u, 3u});
            const uint32_t b = builder.Id();
            builder.Emit(kOpVectorShuffle,
                         {emitter.type_vec4, b, sources[1], emitter.zero_vec4,
                          0u, 1u, 3u, 3u});
            const uint32_t dot = builder.Id();
            builder.Emit(kOpDot, {emitter.type_float, dot, a, b});
            const uint32_t splat = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, splat, dot, dot, dot, dot});
            value = builder.Id();
            builder.Emit(kOpFAdd,
                         {emitter.type_vec4, value, splat, sources[2]});
        } else if (opcode == kOpcodeLit) {
            // lit: x=1, y=max(src.x,0), z=src.x>0 ? pow(max(src.y,0),src.w) : 0,
            // w=1 (the D3D9 exponent clamp to [-128,128] is not applied).
            const uint32_t one = emitter.Extract(emitter.one_vec4, 0);
            const uint32_t zero = emitter.Extract(emitter.zero_vec4, 0);
            const uint32_t sx = emitter.Extract(sources[0], 0);
            const uint32_t sy = emitter.Extract(sources[0], 1);
            const uint32_t sw = emitter.Extract(sources[0], 3);
            const uint32_t max_x =
                emitter.ExtInst(40, {sx, zero}, emitter.type_float);
            const uint32_t max_y =
                emitter.ExtInst(40, {sy, zero}, emitter.type_float);
            const uint32_t power =
                emitter.ExtInst(26, {max_y, sw}, emitter.type_float);
            const uint32_t positive = builder.Id();
            builder.Emit(kOpFOrdGreaterThan,
                         {emitter.type_bvec4, positive, sources[0],
                          emitter.zero_vec4});
            const uint32_t condition =
                emitter.Extract(positive, 0, emitter.type_bool);
            const uint32_t z = builder.Id();
            builder.Emit(kOpSelect,
                         {emitter.type_float, z, condition, power, zero});
            value = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, value, one, max_x, z, one});
        } else if (opcode == kOpcodeDst) {
            // dst: (1, src0.y * src1.y, src0.z, src1.w)
            const uint32_t one = emitter.Extract(emitter.one_vec4, 0);
            const uint32_t y0 = emitter.Extract(sources[0], 1);
            const uint32_t y1 = emitter.Extract(sources[1], 1);
            const uint32_t y = builder.Id();
            builder.Emit(kOpFMul, {emitter.type_float, y, y0, y1});
            const uint32_t z = emitter.Extract(sources[0], 2);
            const uint32_t w = emitter.Extract(sources[1], 3);
            value = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, value, one, y, z, w});
        } else if (opcode == kOpcodeDsx || opcode == kOpcodeDsy) {
            value = builder.Id();
            builder.Emit(opcode == kOpcodeDsx ? kOpDPdx : kOpDPdy,
                         {emitter.type_vec4, value, sources[0]});
        } else if (opcode == kOpcodeSgn) {
            value = emitter.ExtInst(6, {sources[0]});  // FSign
        } else if (opcode == kOpcodeMova) {
            // Address register move: round to the nearest integer.
            value = emitter.ExtInst(1, {sources[0]});  // Round
        } else if (opcode == kOpcodeExpp) {
            // dest.x = 2^floor(x), dest.y = frac(x), dest.z = 2^x, dest.w = 1.
            const uint32_t floor_value = emitter.ExtInst(8, {sources[0]});
            const uint32_t pow_floor = emitter.ExtInst(29, {floor_value});
            const uint32_t fraction = builder.Id();
            builder.Emit(kOpFSub,
                         {emitter.type_vec4, fraction, sources[0], floor_value});
            const uint32_t pow_value = emitter.ExtInst(29, {sources[0]});
            const uint32_t px = emitter.Extract(pow_floor, 0);
            const uint32_t fy = emitter.Extract(fraction, 0);
            const uint32_t pz = emitter.Extract(pow_value, 0);
            const uint32_t one = emitter.Extract(emitter.one_vec4, 0);
            value = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, value, px, fy, pz, one});
        } else if (opcode == kOpcodeLogp) {
            // dest.x = floor(log2(x)), dest.y = log2(x) - floor, dest.z =
            // log2(x), dest.w = 1.
            const uint32_t log_value = emitter.ExtInst(30, {sources[0]});
            const uint32_t floor_log = emitter.ExtInst(8, {log_value});
            const uint32_t mantissa = builder.Id();
            builder.Emit(kOpFSub,
                         {emitter.type_vec4, mantissa, log_value, floor_log});
            const uint32_t ex = emitter.Extract(floor_log, 0);
            const uint32_t my = emitter.Extract(mantissa, 0);
            const uint32_t lz = emitter.Extract(log_value, 0);
            const uint32_t one = emitter.Extract(emitter.one_vec4, 0);
            value = builder.Id();
            builder.Emit(kOpCompositeConstruct,
                         {emitter.type_vec4, value, ex, my, lz, one});
        } else if (opcode == kOpcodePow) {
            value = emitter.ExtInst(26, {sources[0], sources[1]});  // Pow
        } else if (opcode == kOpcodeNrm) {
            value = emitter.ExtInst(69, {sources[0]});  // Normalize
        } else if (opcode == kOpcodeAbs) {
            value = emitter.ExtInst(4, {sources[0]});  // FAbs
        } else if (opcode == kOpcodeCrs) {
            // cross(a, b) = a.yzx * b.zxy - a.zxy * b.yzx
            const auto shuffle = [&](uint32_t vector, std::array<uint32_t, 4> indices) {
                const uint32_t result = builder.Id();
                builder.Emit(kOpVectorShuffle,
                             {emitter.type_vec4, result, vector, vector,
                              indices[0], indices[1], indices[2], indices[3]});
                return result;
            };
            const uint32_t a_yzx = shuffle(sources[0], {1, 2, 0, 3});
            const uint32_t b_zxy = shuffle(sources[1], {2, 0, 1, 3});
            const uint32_t a_zxy = shuffle(sources[0], {2, 0, 1, 3});
            const uint32_t b_yzx = shuffle(sources[1], {1, 2, 0, 3});
            const uint32_t first = builder.Id();
            builder.Emit(kOpFMul, {emitter.type_vec4, first, a_yzx, b_zxy});
            const uint32_t second = builder.Id();
            builder.Emit(kOpFMul, {emitter.type_vec4, second, a_zxy, b_yzx});
            value = builder.Id();
            builder.Emit(kOpFSub, {emitter.type_vec4, value, first, second});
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
            return false;
        }
        ++result.instruction_count;
        i += 1 + length;
    }

        if (!if_stack.empty()) {
            result.error = "if without a matching endif";
            return false;
        }
        if (!rep_stack.empty()) {
            result.error = "rep without a matching endrep";
            return false;
        }
        builder.Emit(kOpReturn, {});
        builder.Emit(kOpFunctionEnd, {});
        emitted_functions.insert(section.function);
        return true;
    };
    // Label functions are emitted before main (and in reverse order) so calls
    // are backward references.
    for (auto it = label_sections.rbegin(); it != label_sections.rend(); ++it) {
        if (!emit_function(*it)) return result;
    }
    if (!emit_function(main_section)) return result;

    // Partition the generated instructions: OpDecorate belongs to the
    // annotation section, which must precede types and globals.
    std::vector<uint32_t> names;
    std::vector<uint32_t> decorations;
    std::vector<uint32_t> body;
    const std::vector<uint32_t>& generated = builder.words;
    for (size_t word = 5; word < generated.size();) {
        const uint32_t instruction = generated[word];
        const uint32_t count = instruction >> 16;
        if (count == 0 || word + count > generated.size()) break;
        std::vector<uint32_t>& target =
            (instruction & 0xFFFFu) == kOpDecorate
                ? decorations
                : ((instruction & 0xFFFFu) == kOpName ? names : body);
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
    module.words.insert(module.words.end(), names.begin(), names.end());
    module.words.insert(module.words.end(), decorations.begin(), decorations.end());
    module.words.insert(module.words.end(), body.begin(), body.end());
    result.spirv = module.Finish();
    result.success = true;
    return result;
}

} // namespace vultra::translate
