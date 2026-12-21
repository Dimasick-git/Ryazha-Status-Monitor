#include "../../source/SystemClock.hpp"
#include <cassert>
#include <cstring>
int main() {
    char s[64]{};
    monitorClock::format(s, sizeof s, "%Y-%m-%d %H:%M:%S %w %j");
    assert(!strcmp(s,"2026-12-21 23:59:17 1 355"));
    hour = 8;
    monitorClock::format(s, sizeof s, "%H");
    assert(!strcmp(s,"23") && opens == 1);
    ticks += 200000000;
    monitorClock::format(s, sizeof s, "%H");
    assert(!strcmp(s,"08") && opens == 2 && closes == opens);
    monitorClock::format(s, 2, "%H:%M");
    assert(!s[0]);
}
