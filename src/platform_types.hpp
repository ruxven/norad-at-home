#pragma once
#include <chrono>
#include <cstdint>
#include <cstddef>
#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace hud {

using Tick = std::uint64_t;

inline Tick defaultNowMs() {
#ifdef _WIN32
    return static_cast<Tick>(GetTickCount64());
#else
    return static_cast<Tick>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

inline unsigned processSeed() {
#ifdef _WIN32
    return static_cast<unsigned>(GetCurrentProcessId());
#else
    return static_cast<unsigned>(::getpid());
#endif
}

#ifdef _WIN32
// Use native Win32 types when building the Windows target.
using CalendarTime = SYSTEMTIME;
using ColorRef = COLORREF;
using Rect = RECT;
using Point = POINT;
#else
struct CalendarTime {
    unsigned short wYear = 0, wMonth = 0, wDayOfWeek = 0, wDay = 0;
    unsigned short wHour = 0, wMinute = 0, wSecond = 0, wMilliseconds = 0;
};
using ColorRef = std::uint32_t; // 0x00BBGGRR, matches Win32 COLORREF layout
struct Rect  { long left = 0; long top = 0; long right = 0; long bottom = 0; };
struct Point { long x = 0; long y = 0; };
using HDC = void*;
#endif

inline constexpr ColorRef rgb(unsigned r, unsigned g, unsigned b) {
    return static_cast<ColorRef>((r & 0xffu) | ((g & 0xffu) << 8) | ((b & 0xffu) << 16));
}
inline constexpr unsigned getR(ColorRef c) { return static_cast<unsigned>(c) & 0xffu; }
inline constexpr unsigned getG(ColorRef c) { return (static_cast<unsigned>(c) >> 8) & 0xffu; }
inline constexpr unsigned getB(ColorRef c) { return (static_cast<unsigned>(c) >> 16) & 0xffu; }

} // namespace hud

#ifndef _WIN32
using CalendarTime = hud::CalendarTime;
using COLORREF = hud::ColorRef;
using RECT = hud::Rect;
using POINT = hud::Point;
#ifndef RGB
#define RGB(r,g,b) ::hud::rgb((r),(g),(b))
#endif
#ifndef GetRValue
#define GetRValue(c) ::hud::getR(c)
#endif
#ifndef GetGValue
#define GetGValue(c) ::hud::getG(c)
#endif
#ifndef GetBValue
#define GetBValue(c) ::hud::getB(c)
#endif
#endif
