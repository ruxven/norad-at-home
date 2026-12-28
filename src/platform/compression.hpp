#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
namespace hud {
// Decompresses one XPRESS_HUFF block. Returns false on malformed input.
bool xpressHuffmanDecompress(const uint8_t* input, size_t inputSize,
                             std::string& output, size_t outputSize);
}
