#include "vultra/translate/image_export.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace vultra::translate {
namespace {

void WriteU16(std::vector<uint8_t>* out, uint16_t value) {
    out->push_back(static_cast<uint8_t>(value & 0xFF));
    out->push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
}

void WriteU32(std::vector<uint8_t>* out, uint32_t value) {
    out->push_back(static_cast<uint8_t>(value & 0xFF));
    out->push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    out->push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
    out->push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
}

void WriteI32(std::vector<uint8_t>* out, int32_t value) {
    WriteU32(out, static_cast<uint32_t>(value));
}

} // namespace

bool WriteBmp32(const std::filesystem::path& path, uint32_t width,
                uint32_t height, const std::vector<uint8_t>& rgba,
                std::string* error) {
    if (width == 0 || height == 0) {
        if (error) *error = "BMP extent must be nonzero";
        return false;
    }
    if (width > 0x7FFFFFFFu || height > 0x7FFFFFFFu) {
        if (error) *error = "BMP extent exceeds the 32-bit header limit";
        return false;
    }
    const uint64_t pixel_bytes =
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4ull;
    if (pixel_bytes > std::numeric_limits<uint32_t>::max() - 54ull ||
        pixel_bytes != rgba.size()) {
        if (error) *error = "BMP pixel size does not match the extent";
        return false;
    }
    const uint32_t file_size = 54u + static_cast<uint32_t>(pixel_bytes);
    std::vector<uint8_t> header;
    header.reserve(54);
    header.push_back('B');
    header.push_back('M');
    WriteU32(&header, file_size);
    WriteU16(&header, 0);
    WriteU16(&header, 0);
    WriteU32(&header, 54);
    WriteU32(&header, 40);
    WriteI32(&header, static_cast<int32_t>(width));
    WriteI32(&header, static_cast<int32_t>(height));
    WriteU16(&header, 1);
    WriteU16(&header, 32);
    WriteU32(&header, 0);
    WriteU32(&header, static_cast<uint32_t>(pixel_bytes));
    WriteU32(&header, 2835);
    WriteU32(&header, 2835);
    WriteU32(&header, 0);
    WriteU32(&header, 0);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        if (error) *error = "could not open the BMP output";
        return false;
    }
    const auto fail_output = [&](const char* message) {
        file.close();
        std::error_code ec;
        std::filesystem::remove(path, ec);
        if (error) *error = message;
        return false;
    };
    file.write(reinterpret_cast<const char*>(header.data()),
               static_cast<std::streamsize>(header.size()));
    std::vector<uint8_t> row(static_cast<size_t>(width) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t source_y = height - 1u - y;
        const uint8_t* source =
            rgba.data() + static_cast<size_t>(source_y) * width * 4u;
        for (uint32_t x = 0; x < width; ++x) {
            row[x * 4u + 0] = source[x * 4u + 2];
            row[x * 4u + 1] = source[x * 4u + 1];
            row[x * 4u + 2] = source[x * 4u + 0];
            row[x * 4u + 3] = source[x * 4u + 3];
        }
        file.write(reinterpret_cast<const char*>(row.data()),
                   static_cast<std::streamsize>(row.size()));
    }
    if (!file.good()) {
        return fail_output("could not write the BMP output");
    }
    file.flush();
    if (!file.good()) {
        return fail_output("could not flush the BMP output");
    }
    file.close();
    if (file.fail()) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        if (error) *error = "could not close the BMP output";
        return false;
    }
    return true;
}

} // namespace vultra::translate
