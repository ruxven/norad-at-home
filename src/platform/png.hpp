#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace hud {
// Decodes an 8-bit non-interlaced PNG into RGBA pixels (0xAARRGGBB, matching
// GDI+ PixelFormat32bppPARGB bytes copied into a uint32_t on little-endian).
std::vector<uint32_t> decodePngRgba(const std::string& bytes, int width, int height);
}
