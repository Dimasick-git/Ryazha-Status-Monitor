#pragma once
#include <cstdint>
using u64 = uint64_t;
#define R_SUCCEEDED(rc) ((rc) == 0)
enum { TimeType_UserSystemClock = 0 };
struct TimeCalendarTime { int year, month, day, hour, minute, second; };
struct TimeCalendarAdditionalInfo { int wday, yday, DST; };
static u64 ticks = 1;
static int opens = 0, closes = 0, hour = 23;
inline u64 armGetSystemTick() { return ticks; }
inline u64 armTicksToNs(u64 t) { return t; }
inline int timeInitialize() { ++opens; return 0; }
inline void timeExit() { ++closes; }
inline int timeGetCurrentTime(int, u64* n) { *n = 123; return 0; }
inline int timeToCalendarTimeWithMyRule(u64 n, TimeCalendarTime* t, TimeCalendarAdditionalInfo* i) {
    *t = {2026, 12, 21, hour, 59, 17};
    *i = {1, 354, 0};
    return n == 123 ? 0 : 1;
}
#ifdef _WIN32
inline std::tm* localtime_r(const std::time_t* src, std::tm* dst) {
    return localtime_s(dst,src) ? nullptr : dst;
}
#endif
