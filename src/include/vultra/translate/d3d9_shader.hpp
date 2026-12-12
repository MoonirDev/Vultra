#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

struct D3d9ShaderTranslation {
    bool success = false;
    std::string error;
    // SPIR-V module (empty on failure).
    std::vector<uint8_t> spirv;
    // Instructions that were translated, for reporting.
    uint32_t instruction_count = 0;
};

// Translates a D3D9 shader token stream (vs_2_0/ps_2_0 subset) to SPIR-V.
//
// Supported opcodes: mov, add, mul, mad, dp4, def and dcl (declarations are
// skipped; the pipeline's vertex input layout supplies the data). Registers:
// vertex-shader inputs vN, outputs oPos/oN, constants cN and temporaries rN;
// pixel-shader inputs vN, output oCN, constants cN and temporaries rN. Source
// swizzles, full or partial write masks and the negate source modifier are
// supported; anything else fails closed with a described error.
D3d9ShaderTranslation TranslateD3d9Shader(const std::vector<uint8_t>& bytecode,
                                         bool pixel_stage);

} // namespace vultra::translate
