#pragma once
#include <ctime>
#include <switch.h>

namespace monitorClock {
// Read the user clock and the console's current zone together. Only the draw thread uses this cache.
inline void format(char* dst, size_t size, const char* pattern) {
    static u64 checked = 0;
    static std::tm calendar{};
    const u64 tick = armGetSystemTick();
    if (!checked || armTicksToNs(tick - checked) >= 200000000ULL) {
        checked = tick;
        bool valid = false;
        if (R_SUCCEEDED(timeInitialize())) {
            u64 now = 0;
            TimeCalendarTime date{};
            TimeCalendarAdditionalInfo info{};
            if (R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &now)) &&
                R_SUCCEEDED(timeToCalendarTimeWithMyRule(now, &date, &info))) {
                calendar = {};
                calendar.tm_year = date.year - 1900;
                calendar.tm_mon = date.month - 1;
                calendar.tm_mday = date.day;
                calendar.tm_hour = date.hour;
                calendar.tm_min = date.minute;
                calendar.tm_sec = date.second;
                calendar.tm_wday = info.wday;
                calendar.tm_yday = info.yday;
                calendar.tm_isdst = info.DST != 0;
                valid = true;
            }
            timeExit();
        }
        if (!valid) {
            const time_t now = std::time(nullptr);
            if (!localtime_r(&now, &calendar)) { checked = 0; dst[0] = 0; return; }
        }
    }
    if (!std::strftime(dst, size, pattern, &calendar)) dst[0] = 0;
}
}
