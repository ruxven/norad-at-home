#include "compression.hpp"
#include <algorithm>
#include <array>
#include <cstring>

namespace hud {

// The bundled station catalog stores each XPRESS-Huffman (MS-XCA) block
// behind a 28-byte wrapper: a 24-byte descriptor followed by the compressed
// byte count. The bitstream is most-significant-bit first within little-endian
// 16-bit words; each 64 KiB output chunk starts with a 256-byte table of
// four-bit canonical code lengths for 512 symbols.
bool xpressHuffmanDecompress(const uint8_t* input, size_t inputSize,
                             std::string& output, size_t outputSize) {
    if (!input || inputSize < 28) return false;
    const uint8_t* p = input;
    const uint8_t* end = input + inputSize;
    if (p[4] != 24 || p[7] != 4) return false;
    p += 24;
    uint32_t bytes = 0;
    std::memcpy(&bytes, p, 4);
    p += 4;
    if (bytes != inputSize - 28) return false;
    const size_t original = output.size();
    if (output.size() < original + outputSize) output.resize(original + outputSize);
    char* out = output.data() + original;
    if (bytes == outputSize) {
        std::memcpy(out, p, outputSize);
        return true;
    }

    size_t written = 0;
    while (written < outputSize) {
        if (size_t(end - p) < 260) return false;
        // The first 256 bytes give a four-bit code length per symbol.
        unsigned count[16]{}, first[16]{}, begin[16]{};
        unsigned symbols[512]{};
        auto codeLength = [&](int i) -> unsigned {
            return unsigned((p[i / 2] >> (4 * (i % 2))) & 15);
        };
        for (int i = 0; i < 512; ++i) {
            const unsigned length = codeLength(i);
            if (length) ++count[length];
        }
        int index = 0;
        for (int n = 1; n <= 15; ++n) {
            first[n] = (first[n - 1] + count[n - 1]) * 2;
            begin[n] = unsigned(index);
            for (int i = 0; i < 512; ++i)
                if (codeLength(i) == unsigned(n)) symbols[index++] = unsigned(i);
        }
        p += 256;

        uint32_t window = 0;
        int available = 0;
        auto refill = [&] {
            if (end - p < 2) return false;
            window |= uint32_t(p[0] | (p[1] << 8)) << (16 - available);
            p += 2;
            available += 16;
            return true;
        };
        if (!refill() || !refill()) return false;
        auto consume = [&](int n) {
            window <<= n;
            available -= n;
            return available >= 16 || refill();
        };
        const size_t stop = std::min(outputSize, written + 65536);
        while (written < stop) {
            int n = 1;
            unsigned code = 0;
            for (; n <= 15; ++n) {
                code = (window >> (32 - n)) - first[n];
                if (code < count[n]) break;
            }
            if (n > 15 || !consume(n)) return false;
            const auto symbol = symbols[begin[n] + code];
            if (symbol < 256) {
                out[written++] = char(symbol);
                continue;
            }
            const unsigned extra = (symbol - 256) >> 4;
            const unsigned distance =
                (1u << extra) + (extra ? window >> (32 - extra) : 0);
            unsigned length = symbol & 15;
            if (length == 15) {
                if (p == end) return false;
                length += *p++;
                if (length == 270) {
                    if (end - p < 2) return false;
                    length = unsigned(p[0] | (p[1] << 8));
                    p += 2;
                }
            }
            length += 3;
            if (!consume(int(extra)) || distance > written ||
                length > outputSize - written)
                return false;
            while (length--) {
                out[written] = out[written - distance];
                ++written;
            }
        }
    }
    return written == outputSize;
}

} // namespace hud
