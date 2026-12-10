#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace vultra::translate {

// Writes tightly packed RGBA8 pixels to a 32-bit bottom-up BMP (BGRA rows,
// BITMAPINFOHEADER, BI_RGB). Returns false and sets `error` on invalid extent,
// size mismatch or file failure.
bool WriteBmp32(const std::filesystem::path& path, uint32_t width,
                uint32_t height, const std::vector<uint8_t>& rgba,
                std::string* error);

} // namespace vultra::translate
