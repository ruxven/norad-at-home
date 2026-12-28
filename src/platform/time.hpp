#pragma once
#include "../platform_types.hpp"
#include <ctime>

namespace hud {

// Absolute schedule instants in hud use seconds since the Windows FILETIME
// epoch (1601-01-01 UTC). Convert at the platform boundary.
inline constexpr std::uint64_t fileTimeEpochOffsetSeconds = 11644473600ULL;

inline std::uint64_t fileTimeTicksToSeconds(std::uint64_t ticks) {
    return ticks / 10000000ULL;
}

inline std::uint64_t secondsToFileTimeTicks(std::uint64_t seconds) {
    return seconds * 10000000ULL;
}

namespace detail {
inline bool utcTm(std::time_t t, std::tm& out) {
#ifdef _WIN32
    return gmtime_s(&out, &t) == 0;
#else
    return gmtime_r(&t, &out) != nullptr;
#endif
}
inline bool localTm(std::time_t t, std::tm& out) {
#ifdef _WIN32
    return localtime_s(&out, &t) == 0;
#else
    return localtime_r(&t, &out) != nullptr;
#endif
}
inline std::time_t tmToUtcSeconds(std::tm& tm) {
#ifdef _WIN32
    return _mkgmtime(&tm);
#else
    return timegm(&tm);
#endif
}
} // namespace detail

inline CalendarTime calendarFromTm(const std::tm& tm) {
    CalendarTime out{};
    out.wYear = static_cast<unsigned short>(tm.tm_year + 1900);
    out.wMonth = static_cast<unsigned short>(tm.tm_mon + 1);
    out.wDay = static_cast<unsigned short>(tm.tm_mday);
    out.wDayOfWeek = static_cast<unsigned short>(tm.tm_wday);
    out.wHour = static_cast<unsigned short>(tm.tm_hour);
    out.wMinute = static_cast<unsigned short>(tm.tm_min);
    out.wSecond = static_cast<unsigned short>(tm.tm_sec);
    return out;
}

inline CalendarTime calendarFromFileTimeSeconds(std::uint64_t fileTimeSeconds) {
    std::tm tm{};
    if (fileTimeSeconds < fileTimeEpochOffsetSeconds) return {};
    const auto unixSec = static_cast<std::time_t>(fileTimeSeconds - fileTimeEpochOffsetSeconds);
    if (!detail::utcTm(unixSec, tm)) return {};
    return calendarFromTm(tm);
}

inline CalendarTime localCalendarFromFileTimeSeconds(std::uint64_t fileTimeSeconds) {
    std::tm tm{};
    if (fileTimeSeconds < fileTimeEpochOffsetSeconds) return {};
    const auto unixSec = static_cast<std::time_t>(fileTimeSeconds - fileTimeEpochOffsetSeconds);
    if (!detail::localTm(unixSec, tm)) return {};
    return calendarFromTm(tm);
}

inline std::uint64_t calendarToFileTimeSeconds(const CalendarTime& st) {
    if (st.wMonth < 1 || st.wMonth > 12 || st.wDay < 1 || st.wDay > 31 ||
        st.wHour > 23 || st.wMinute > 59 || st.wSecond > 59 || st.wYear < 1970) return 0;
    std::tm tm{};
    tm.tm_year = static_cast<int>(st.wYear) - 1900;
    tm.tm_mon = static_cast<int>(st.wMonth) - 1;
    tm.tm_mday = static_cast<int>(st.wDay);
    tm.tm_hour = static_cast<int>(st.wHour);
    tm.tm_min = static_cast<int>(st.wMinute);
    tm.tm_sec = static_cast<int>(st.wSecond);
    // timegm/_mkgmtime normalize their argument in place; convert a copy and
    // compare the round trip against the requested calendar fields.
    std::tm normalized = tm;
    const auto sec = detail::tmToUtcSeconds(normalized);
    if (sec < 0) return 0;
    // Reject out-of-range dates (e.g. Feb 30) the way SystemTimeToFileTime does.
    std::tm check{};
    if (!detail::utcTm(static_cast<std::time_t>(sec), check)) return 0;
    if (check.tm_year != tm.tm_year || check.tm_mon != tm.tm_mon ||
        check.tm_mday != tm.tm_mday || check.tm_hour != tm.tm_hour ||
        check.tm_min != tm.tm_min || check.tm_sec != tm.tm_sec) return 0;
    return static_cast<std::uint64_t>(sec) + fileTimeEpochOffsetSeconds;
}

} // namespace hud
