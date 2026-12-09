// Test-only backend double for the checked DXBC-to-SPIR-V wrapper. It never
// translates shader code; it writes a known SPIR-V header or a deliberately bad
// result so the wrapper's process/argument/output validation can be tested.
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const std::string mode = argv[1];
    const std::string input_path = argv[2];
    const std::string output_path = argv[3];

    std::ifstream input(input_path, std::ios::binary | std::ios::ate);
    if (!input) return 3;
    const auto input_size = input.tellg();
    if (input_size <= 0) return 4;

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
    if (mode == "valid") {
        const uint32_t header[5] = {0x07230203u, 0x00010000u, 0u, 1u, 0u};
        output.write(reinterpret_cast<const char*>(header), sizeof(header));
        return output.good() ? 0 : 6;
    }
    return 2;
}
