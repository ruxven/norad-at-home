#include "png.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace hud {
namespace {
struct Inflater {
    const uint8_t* data;
    size_t size, pos = 0;
    uint32_t bitBuffer = 0;
    int bitCount = 0;
    bool failed = false;

    uint32_t bits(int n) {
        while (bitCount < n) {
            if (pos >= size) { failed = true; return 0; }
            bitBuffer |= uint32_t(data[pos++]) << bitCount;
            bitCount += 8;
        }
        uint32_t v = n == 32 ? bitBuffer : (bitBuffer & ((uint32_t(1) << n) - 1));
        bitBuffer >>= n;
        bitCount -= n;
        return v;
    }
    void align() { bitBuffer = 0; bitCount = 0; }
    bool stored(std::vector<uint8_t>& out) {
        align();
        if (pos + 4 > size) return false;
        unsigned len = data[pos] | (data[pos + 1] << 8);
        unsigned nlen = data[pos + 2] | (data[pos + 3] << 8);
        pos += 4;
        if ((len ^ 0xffff) != nlen || pos + len > size) return false;
        out.insert(out.end(), data + pos, data + pos + len);
        pos += len;
        return true;
    }
    struct Table {
        std::vector<int> counts, symbols;
        int maxBits = 0;
        bool build(const std::vector<int>& lengths, int max) {
            maxBits = max;
            counts.assign(max + 1, 0);
            for (int l : lengths) {
                if (l > max) return false;
                ++counts[l];
            }
            counts[0] = 0;
            std::vector<int> off(max + 1, 0);
            for (int i = 1; i < max; ++i) off[i + 1] = off[i] + counts[i];
            symbols.assign(lengths.size(), 0);
            for (size_t s = 0; s < lengths.size(); ++s) {
                int l = lengths[s];
                if (l) symbols[off[l]++] = int(s);
            }
            return true;
        }
        int decode(Inflater& in) const {
            int code = 0, first = 0, index = 0;
            for (int len = 1; len <= maxBits; ++len) {
                code = (code << 1) | int(in.bits(1));
                int count = counts[len];
                if (code - count < first) return symbols[index + (code - first)];
                first = (first + count) << 1;
                index += count;
            }
            return -1;
        }
    };
    static void fixedTables(Table& lit, Table& dist) {
        std::vector<int> l(288, 0), d(32, 5);
        for (int i = 0; i <= 143; ++i) l[i] = 8;
        for (int i = 144; i <= 255; ++i) l[i] = 9;
        for (int i = 256; i <= 279; ++i) l[i] = 7;
        for (int i = 280; i <= 287; ++i) l[i] = 8;
        lit.build(l, 15);
        dist.build(d, 15);
    }
    bool dynamicTables(Table& lit, Table& dist) {
        int hlit = int(bits(5)) + 257;
        int hdist = int(bits(5)) + 1;
        int hclen = int(bits(4)) + 4;
        static const int order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
        std::vector<int> cl(19, 0);
        for (int i = 0; i < hclen; ++i) cl[order[i]] = int(bits(3));
        Table codeLen;
        if (!codeLen.build(cl, 7)) return false;
        std::vector<int> lengths;
        lengths.reserve(hlit + hdist);
        while (int(lengths.size()) < hlit + hdist) {
            int sym = codeLen.decode(*this);
            if (sym < 0) return false;
            if (sym < 16) lengths.push_back(sym);
            else if (sym == 16) {
                if (lengths.empty()) return false;
                int repeat = int(bits(2)) + 3;
                int v = lengths.back();
                while (repeat-- && int(lengths.size()) < hlit + hdist) lengths.push_back(v);
            } else if (sym == 17) {
                int repeat = int(bits(3)) + 3;
                while (repeat-- && int(lengths.size()) < hlit + hdist) lengths.push_back(0);
            } else if (sym == 18) {
                int repeat = int(bits(7)) + 11;
                while (repeat-- && int(lengths.size()) < hlit + hdist) lengths.push_back(0);
            } else return false;
        }
        if (failed) return false;
        std::vector<int> ll(lengths.begin(), lengths.begin() + hlit);
        std::vector<int> dl(lengths.begin() + hlit, lengths.end());
        return lit.build(ll, 15) && dist.build(dl, 15);
    }
    bool run(std::vector<uint8_t>& out, size_t expected) {
        static const int lenBase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
        static const int lenExtra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
        static const int distBase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
        static const int distExtra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
        while (!failed) {
            const int header = int(bits(3));
            if (failed) return false;
            const bool final = (header & 1) != 0;
            const int type = (header >> 1) & 3;
            if (type == 0) {
                if (!stored(out)) return false;
            } else if (type == 1 || type == 2) {
                Table lit, dist;
                if (type == 1) fixedTables(lit, dist);
                else if (!dynamicTables(lit, dist)) return false;
                for (;;) {
                    int sym = lit.decode(*this);
                    if (sym < 0 || failed) return false;
                    if (sym < 256) out.push_back(uint8_t(sym));
                    else if (sym == 256) break;
                    else {
                        int li = sym - 257;
                        if (li >= 29) return false;
                        int len = lenBase[li] + int(bits(lenExtra[li]));
                        int di = dist.decode(*this);
                        if (di < 0 || di >= 30) return false;
                        int d = distBase[di] + int(bits(distExtra[di]));
                        if (d <= 0 || size_t(d) > out.size()) return false;
                        for (int k = 0; k < len; ++k) out.push_back(out[out.size() - size_t(d)]);
                    }
                    if (out.size() > expected + 1024 * 1024) return false;
                }
            } else return false;
            if (final || out.size() >= expected) break;
        }
        return !failed;
    }
};

uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
int paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
} // namespace

std::vector<uint32_t> decodePngRgba(const std::string& bytes, int wantW, int wantH) {
    static const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    if (bytes.size() < 33 || std::memcmp(bytes.data(), sig, 8) != 0) return {};
    size_t pos = 8;
    int width = 0, height = 0, bitDepth = 0, colorType = 0, interlace = 0;
    std::vector<uint8_t> idat;
    std::vector<uint8_t> palette;
    while (pos + 12 <= bytes.size()) {
        const auto* p = reinterpret_cast<const uint8_t*>(bytes.data() + pos);
        uint32_t len = be32(p);
        if (pos + 12 + len > bytes.size()) return {};
        const char* type = bytes.data() + pos + 4;
        const uint8_t* body = p + 8;
        if (!std::memcmp(type, "IHDR", 4) && len >= 13) {
            width = int(be32(body)); height = int(be32(body + 4));
            bitDepth = body[8]; colorType = body[9]; interlace = body[12];
        } else if (!std::memcmp(type, "PLTE", 4)) {
            palette.assign(body, body + len);
        } else if (!std::memcmp(type, "IDAT", 4)) {
            idat.insert(idat.end(), body, body + len);
        } else if (!std::memcmp(type, "IEND", 4)) break;
        pos += 12 + len;
    }
    if (width <= 0 || height <= 0 || width != wantW || height != wantH || bitDepth != 8 ||
        interlace != 0 || (colorType != 2 && colorType != 6 && colorType != 3))
        return {};
    int channels = colorType == 6 ? 4 : colorType == 2 ? 3 : 1;
    size_t rowBytes = size_t(width) * channels;
    std::vector<uint8_t> raw;
    raw.reserve((rowBytes + 1) * size_t(height));
    // IDAT is a zlib stream: skip its two-byte header before the deflate blocks.
    Inflater inflater{idat.data(), idat.size(), 2};
    if (!inflater.run(raw, (rowBytes + 1) * size_t(height)) || raw.size() < (rowBytes + 1) * size_t(height))
        return {};
    std::vector<uint8_t> pixels(rowBytes * size_t(height), 0);
    for (int y = 0; y < height; ++y) {
        const uint8_t filter = raw[size_t(y) * (rowBytes + 1)];
        const uint8_t* src = raw.data() + size_t(y) * (rowBytes + 1) + 1;
        uint8_t* dst = pixels.data() + size_t(y) * rowBytes;
        const uint8_t* prev = y ? pixels.data() + size_t(y - 1) * rowBytes : nullptr;
        for (size_t x = 0; x < rowBytes; ++x) {
            int a = x >= size_t(channels) ? dst[x - channels] : 0;
            int b = prev ? prev[x] : 0;
            int c = prev && x >= size_t(channels) ? prev[x - channels] : 0;
            int v = src[x];
            if (filter == 1) v += a;
            else if (filter == 2) v += b;
            else if (filter == 3) v += (a + b) / 2;
            else if (filter == 4) v += paeth(a, b, c);
            dst[x] = uint8_t(v);
        }
    }
    std::vector<uint32_t> out(size_t(width) * size_t(height), 0);
    for (int y = 0; y < height; ++y) {
        const uint8_t* row = pixels.data() + size_t(y) * rowBytes;
        for (int x = 0; x < width; ++x) {
            uint32_t r = 0, g = 0, b = 0, a = 255;
            if (colorType == 6) {
                r = row[x*4]; g = row[x*4+1]; b = row[x*4+2]; a = row[x*4+3];
            } else if (colorType == 2) {
                r = row[x*3]; g = row[x*3+1]; b = row[x*3+2];
            } else {
                size_t pi = size_t(row[x]) * 3;
                if (pi + 2 < palette.size()) { r = palette[pi]; g = palette[pi+1]; b = palette[pi+2]; }
            }
            out[size_t(y) * size_t(width) + x] = uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | (uint32_t(a) << 24);
        }
    }
    return out;
}
} // namespace hud
