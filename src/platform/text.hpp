#pragma once
#include <cwctype>
#include <string>
#include <string_view>

namespace hud {
// ASCII-oriented helpers matching the Win32 character classifications used by
// the legacy feed code without depending on the process locale or Win32 APIs.
inline wchar_t upperW(wchar_t ch) {
    if (ch >= L'a' && ch <= L'z') return wchar_t(ch - L'a' + L'A');
    if (ch >= 0x00e0 && ch <= 0x00fe && ch != 0x00f7) return wchar_t(ch - 0x20);
    return ch;
}
inline wchar_t lowerW(wchar_t ch) {
    if (ch >= L'A' && ch <= L'Z') return wchar_t(ch - L'A' + L'a');
    if (ch >= 0x00c0 && ch <= 0x00de && ch != 0x00d7) return wchar_t(ch + 0x20);
    return ch;
}
inline void upperInPlace(std::wstring& s) { for (auto& ch : s) ch = upperW(ch); }
inline void lowerInPlace(std::wstring& s) { for (auto& ch : s) ch = lowerW(ch); }
inline bool isAlphaW(wchar_t ch) {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') || (ch >= 0x00c0 && ch <= 0x02af && ch != 0x00d7 && ch != 0x00f7);
}
inline bool isUpperW(wchar_t ch) {
    return (ch >= L'A' && ch <= L'Z') || (ch >= 0x00c0 && ch <= 0x00de && ch != 0x00d7);
}
inline bool isDigitW(wchar_t ch) { return ch >= L'0' && ch <= L'9'; }
inline bool isHexW(wchar_t ch) {
    return (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F');
}
inline bool isSpaceW(wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\n' || ch == L'\r' || ch == L'\f' || ch == L'\v' ||
           ch == 0x00a0 || ch == 0x1680 || (ch >= 0x2000 && ch <= 0x200a) || ch == 0x2028 || ch == 0x2029 ||
           ch == 0x202f || ch == 0x205f || ch == 0x3000;
}
inline bool isAlnumW(wchar_t ch) { return isAlphaW(ch) || isDigitW(ch); }
inline bool isHighSurrogate(wchar_t ch) { return sizeof(wchar_t)==2 && ch>=0xd800 && ch<=0xdbff; }
inline std::wstring upperCopy(std::wstring s) { upperInPlace(s); return s; }
inline std::wstring lowerCopy(std::wstring s) { lowerInPlace(s); return s; }
} // namespace hud
