// Test-only backend double for the checked DXBC-to-SPIR-V wrapper. It never
// translates shader code; it writes a known SPIR-V header or a deliberately bad
// result so the wrapper's process/argument/output validation can be tested.
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>

int main(int argc, char** argv) {
    std::string mode;
    std::string input_path;
    std::string output_path;
    if (argc == 6 && std::strcmp(argv[1], "-b") == 0 &&
        std::strcmp(argv[2], "spirv-binary") == 0 &&
        std::strcmp(argv[3], "-o") == 0) {
        // vkd3d-compiler -b spirv-binary -o <output> <input>
        mode = "valid";
        output_path = argv[4];
        input_path = argv[5];
    } else if (argc == 4 && std::strcmp(argv[2], "--spv") == 0) {
        // dxbc_compiler <input> --spv <output>
        mode = "valid";
        input_path = argv[1];
        output_path = argv[3];
    } else if (argc == 4) {
        mode = argv[1];
        input_path = argv[2];
        output_path = argv[3];
    } else {
        return 2;
    }

    std::ifstream input(input_path, std::ios::binary | std::ios::ate);
    if (!input) return 3;
    const auto input_size = input.tellg();
    if (input_size <= 0) return 4;
    if (mode == "timeout") {
        Sleep(1000);
        return 0;
    }

    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) return 5;
    if (mode == "fail") return 7;
    if (mode == "empty") return 0;
    if (mode == "garbage") {
        const char text[20] = {'n', 'o', 't', '-', 's', 'p', 'i', 'r', 'v',
                               '!', '!', '!', '!', '!', '!', '!', '!', '!',
                               '!', '!'};
        output.write(text, sizeof(text));
        return output.good() ? 0 : 6;
    }
    if (mode == "short") {
        const uint32_t magic = 0x07230203u;
        output.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        return output.good() ? 0 : 6;
    }
    if (mode == "bad-bound" || mode == "bad-schema") {
        uint32_t header[5] = {0x07230203u, 0x00010000u, 0u, 1u, 0u};
        if (mode == "bad-bound") header[3] = 0u;
        if (mode == "bad-schema") header[4] = 1u;
        output.write(reinterpret_cast<const char*>(header), sizeof(header));
        return output.good() ? 0 : 6;
    }
    if (mode == "valid") {
        const uint32_t header[5] = {0x07230203u, 0x00010000u, 0u, 1u, 0u};
        output.write(reinterpret_cast<const char*>(header), sizeof(header));
        return output.good() ? 0 : 6;
    }
    return 2;
}
