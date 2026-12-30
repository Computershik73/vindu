/* The time zone, with --zone "Russia Time Zone 3,240": 1 the difference between local time and Greenwich's, 2 GetTimeZoneInformation, 4 the zone's own name; 7 is right. */
#include <windows.h>
void start(void) {
    int r = 0;
    FILETIME u, l;
    TIME_ZONE_INFORMATION z;
    DYNAMIC_TIME_ZONE_INFORMATION d;
    GetSystemTimeAsFileTime(&u);
    FileTimeToLocalFileTime(&u, &l);
    if (((LONGLONG)l.dwHighDateTime << 32 | l.dwLowDateTime) - ((LONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime) == 240 * 600000000LL) r |= 1;
    if (GetTimeZoneInformation(&z) == TIME_ZONE_ID_UNKNOWN && z.Bias == -240) r |= 2;
    if (GetDynamicTimeZoneInformation(&d) != TIME_ZONE_ID_INVALID && !lstrcmpW(d.TimeZoneKeyName, L"Russia Time Zone 3")) r |= 4;
    ExitProcess(r);
}
