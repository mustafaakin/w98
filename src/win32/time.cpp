// FILETIME / SYSTEMTIME / DOS date conversions.
#include "k32.h"
#include <ctime>
#define K(n, c) KAPI("kernel32.dll", n, c)

struct ST { u16 y, mo, dow, d, h, mi, s, ms; };
static s64 days_from_civil(s64 y, unsigned m, unsigned d) {
    y -= m <= 2;
    s64 era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = y - era * 400;
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(s64 z, ST& t) {
    t.dow = ((z % 7) + 11) % 7;
    z += 719468;
    s64 era = (z >= 0 ? z : z - 146096) / 146097; unsigned doe = z - era * 146097;
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    s64 y = yoe + era * 400; unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153; t.d = doy - (153 * mp + 2) / 5 + 1;
    t.mo = mp < 10 ? mp + 3 : mp - 9; t.y = y + (t.mo <= 2);
}
static const s64 EPOCH = 134774;  // days 1601..1970
static ST ft_to_st(u64 ft) {
    ST t; u64 ms = ft / 10000; s64 days = ms / 86400000; u32 r = ms % 86400000;
    civil_from_days(days - EPOCH, t);
    t.h = r / 3600000; t.mi = r / 60000 % 60; t.s = r / 1000 % 60; t.ms = r % 1000; return t;
}
static bool st_to_ft(const ST& t, u64& ft) {
    static const int dm[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (t.y < 1601 || t.y > 30827 || t.mo < 1 || t.mo > 12 || t.d < 1 || t.d > dm[t.mo - 1] || t.h > 23 || t.mi > 59 || t.s > 59 || t.ms > 999) return false;
    if (t.mo == 2 && t.d == 29 && !((t.y % 4 == 0 && t.y % 100) || t.y % 400 == 0)) return false;
    u64 ms = (days_from_civil(t.y, t.mo, t.d) + EPOCH) * 86400000ull + ((t.h * 60 + t.mi) * 60 + t.s) * 1000ull + t.ms;
    ft = ms * 10000; return true;
}
// Local time equals UTC here: GetTimeZoneInformation reports a zero bias, and the
// conversions below stay consistent with that.
static s64 bias() { return 0; }

K(GetLocalTime, 1) { ST t = ft_to_st(ft_now() + bias()); memcpy(gptr(a[0]), &t, 16); return 0; }
K(GetSystemTime, 1) { ST t = ft_to_st(ft_now()); memcpy(gptr(a[0]), &t, 16); return 0; }
K(GetSystemTimeAsFileTime, 1) { wr<u64>(a[0], ft_now()); return 0; }
K(GetSystemTimePreciseAsFileTime, 1) { wr<u64>(a[0], ft_now()); return 0; }
K(SetLocalTime, 1) { return 1; }
K(SetSystemTime, 1) { return 1; }
K(GetTimeZoneInformation, 1) { memset(gptr(a[0]), 0, 172); atow(a[0] + 4, "GMT Standard Time", 32); atow(a[0] + 88, "GMT Daylight Time", 32); return 0; }
K(FileTimeToLocalFileTime, 2) { wr<u64>(a[1], rd<u64>(a[0]) + bias()); return 1; }
K(LocalFileTimeToFileTime, 2) { wr<u64>(a[1], rd<u64>(a[0]) - bias()); return 1; }
K(CompareFileTime, 2) { u64 x = rd<u64>(a[0]), y = rd<u64>(a[1]); return x < y ? -1 : x > y; }
K(FileTimeToSystemTime, 2) {
    u64 f = rd<u64>(a[0]); if (f >> 63) return k_err(87);
    ST t = ft_to_st(f); memcpy(gptr(a[1]), &t, 16); return 1;
}
K(SystemTimeToFileTime, 2) {
    ST t; memcpy(&t, gptr(a[0]), 16); u64 f;
    if (!st_to_ft(t, f)) return k_err(87);
    wr<u64>(a[1], f); return 1;
}
K(SystemTimeToTzSpecificLocalTime, 3) { memmove(gptr(a[2]), gptr(a[1]), 16); return 1; }
K(FileTimeToDosDateTime, 3) {
    ST t = ft_to_st(rd<u64>(a[0]));
    if (t.y < 1980 || t.y > 2107) return k_err(87);
    w16(a[1], (t.y - 1980) << 9 | t.mo << 5 | t.d); w16(a[2], t.h << 11 | t.mi << 5 | t.s / 2); return 1;
}
K(DosDateTimeToFileTime, 3) {
    u32 d = a[0] & 0xffff, tm = a[1] & 0xffff;
    ST t{(u16)(1980 + (d >> 9)), (u16)(d >> 5 & 15), 0, (u16)(d & 31), (u16)(tm >> 11), (u16)(tm >> 5 & 63), (u16)((tm & 31) * 2), 0};
    u64 f; if (!st_to_ft(t, f)) return k_err(87);
    wr<u64>(a[2], f); return 1;
}
K(GetProcessTimes, 5) {
    for (int i = 1; i < 5; i++) if (a[i]) wr<u64>(a[i], i == 1 ? ft_now() - now_us() * 10 : i == 4 ? now_us() * 10 : 0);
    return 1;
}
K(GetThreadTimes, 5) { return k_call(api_GetProcessTimes, {a[0], a[1], a[2], a[3], a[4]}); }
