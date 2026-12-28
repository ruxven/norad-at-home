#pragma once
#include <string>

namespace hud {

// Strict UTF-8 <-> wide string conversion without platform APIs.
// Rejects overlong forms, surrogate code points, > U+10FFFF, stray
// continuations and truncated sequences by returning an empty result,
// matching MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ...).
// Handles both UTF-16 (Windows wchar_t) and UTF-32 (Linux wchar_t).
inline std::wstring wideFromUtf8(const std::string& s) {
    std::wstring out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        unsigned code = 0;
        size_t need = 0;
        if (c < 0x80u) { code = c; need = 0; }
        else if ((c & 0xe0u) == 0xc0u) { code = c & 0x1fu; need = 1; }
        else if ((c & 0xf0u) == 0xe0u) { code = c & 0x0fu; need = 2; }
        else if ((c & 0xf8u) == 0xf0u) { code = c & 0x07u; need = 3; }
        else return {};
        if (i + need >= s.size()) return {};
        for (size_t k = 1; k <= need; ++k) {
            const auto cont = static_cast<unsigned char>(s[i + k]);
            if ((cont & 0xc0u) != 0x80u) return {};
            code = (code << 6) | (cont & 0x3fu);
        }
        if ((need == 1 && code < 0x80u) || (need == 2 && code < 0x800u) ||
            (need == 3 && code < 0x10000u) || code > 0x10ffffu ||
            (code >= 0xd800u && code <= 0xdfffu)) return {};
        if constexpr (sizeof(wchar_t) == 2) {
            if (code >= 0x10000u) {
                code -= 0x10000u;
                out.push_back(static_cast<wchar_t>(0xd800u + (code >> 10)));
                out.push_back(static_cast<wchar_t>(0xdc00u + (code & 0x3ffu)));
            } else {
                out.push_back(static_cast<wchar_t>(code));
            }
        } else {
            out.push_back(static_cast<wchar_t>(code));
        }
        i += need + 1;
    }
    return out;
}

// Encode std::wstring (UTF-16 or UTF-32 wchar_t) to UTF-8. Unpaired
// surrogates are skipped so callers never emit invalid UTF-8 paths/JSON.
inline std::string utf8FromWide(const std::wstring& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned code = static_cast<unsigned>(s[i]);
        if constexpr (sizeof(wchar_t) == 2) {
            if (code >= 0xd800u && code <= 0xdbffu) {
                if (i + 1 < s.size()) {
                    const unsigned lo = static_cast<unsigned>(s[i + 1]);
                    if (lo >= 0xdc00u && lo <= 0xdfffu) {
                        code = 0x10000u + ((code - 0xd800u) << 10) + (lo - 0xdc00u);
                        ++i;
                    } else continue;
                } else continue;
            } else if (code >= 0xdc00u && code <= 0xdfffu) {
                continue;
            }
        }
        if (code > 0x10ffffu || (code >= 0xd800u && code <= 0xdfffu)) continue;
        if (code < 0x80u) {
            out.push_back(static_cast<char>(code));
        } else if (code < 0x800u) {
            out.push_back(static_cast<char>(0xc0u | (code >> 6)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3fu)));
        } else if (code < 0x10000u) {
            out.push_back(static_cast<char>(0xe0u | (code >> 12)));
            out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3fu)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3fu)));
        } else {
            out.push_back(static_cast<char>(0xf0u | (code >> 18)));
            out.push_back(static_cast<char>(0x80u | ((code >> 12) & 0x3fu)));
            out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3fu)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3fu)));
        }
    }
    return out;
}

} // namespace hud
