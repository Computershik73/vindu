// The time zone: Android says its Windows name and how far from Greenwich it is now (--zone "Russia Time Zone 3,240"); the rest of it, the names and when
// summer time comes and goes, is in Windows' registry. Its ways in: the shared page, NtQuerySystemInformation 44 and 102, the registry itself.
#include "nt.h"

std::string g_zone;  // "" is Greenwich
struct Moment { u16 year, month, weekday, day, hour, minute, second, ms; };    // SYSTEMTIME, as in the registry
struct Rules { i32 bias, standard, daylight; Moment standardFrom, daylightFrom; };  // TZI
static Rules g_rules;
static wstr g_names[3];  // the standard one's, the summer one's, the key
static u32 g_season;     // 0 there is no summer time, 1 standard, 2 summer
static i64 g_minutes;    // what is to be added to local time for Greenwich's

static const char CURRENT[] = "\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation";

void zoneInit(u8* page) {
    size_t comma = g_zone.rfind(',');
    std::string name = g_zone.substr(0, comma == std::string::npos ? 0 : comma);
    i32 east = comma == std::string::npos ? 0 : atoi(g_zone.c_str() + comma + 1);
    if (name.empty()) name = "UTC";
    std::string key = "\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones\\" + name;
    std::vector<u8> v;
    g_names[2] = wide(name.c_str());
    if (registryGet(wide(key.c_str()), u"TZI", &v) && v.size() == sizeof(Rules)) memcpy(&g_rules, v.data(), sizeof g_rules);
    bool summer = g_rules.daylightFrom.month != 0;
    // A country may have moved its clocks since this Windows was made: the phone is right.
    if (!summer && g_rules.bias != -east) {
        g_rules.bias = -east, g_rules.standard = 0;
        registrySet(key.c_str(), "TZI", 3, &g_rules, sizeof g_rules);
    }
    g_season = !summer ? 0 : -(g_rules.bias + g_rules.daylight) == east ? 2 : 1;
    g_minutes = -static_cast<i64>(east);
    int i = 0;
    for (const char* n : {"Std", "Dlt"}) {
        if (registryGet(wide(key.c_str()), wide(n), &v) && v.size() > 2) g_names[i].assign(reinterpret_cast<const char16_t*>(v.data()), v.size() / 2 - 1);
        else g_names[i] = g_names[2];
        i++;
    }
    registrySetString(CURRENT, "TimeZoneKeyName", name.c_str());
    registrySetString(CURRENT, "StandardName", narrow(g_names[0]).c_str());
    registrySetString(CURRENT, "DaylightName", narrow(g_names[1]).c_str());
    registrySetDword(CURRENT, "Bias", g_rules.bias);
    registrySetDword(CURRENT, "ActiveTimeBias", static_cast<u32>(g_minutes));
    registrySetDword(CURRENT, "StandardBias", g_rules.standard);
    registrySetDword(CURRENT, "DaylightBias", g_rules.daylight);
    registrySet(CURRENT, "StandardStart", 3, &g_rules.standardFrom, 16);
    registrySet(CURRENT, "DaylightStart", 3, &g_rules.daylightFrom, 16);
    i64 bias = g_minutes * 600000000;
    const u32 word[3] = {static_cast<u32>(bias), static_cast<u32>(bias >> 32), static_cast<u32>(bias >> 32)};
    memcpy(page + 0x20, word, 12);
    memcpy(page + 0x240, &g_season, 4);
}

u32 zoneInformation(bool dynamic, u8* o, u32 room, gva len) {  // RTL_TIME_ZONE_INFORMATION, and the longer one with the key's name
    u8 b[432] = {};
    u32 n = dynamic ? sizeof b : 172;
    auto text = [&](u32 at, const wstr& s, u32 most) { memcpy(b + at, s.data(), std::min<size_t>(s.size(), most - 1) * 2); };
    auto moment = [&](u32 at, const Moment& m) {  // TIME_FIELDS: the day of the week is the last there
        const u16 f[8] = {m.year, m.month, m.day, m.hour, m.minute, m.second, m.ms, m.weekday};
        memcpy(b + at, f, 16);
    };
    memcpy(b, &g_rules.bias, 4);
    text(4, g_names[0], 32), moment(68, g_rules.standardFrom), memcpy(b + 84, &g_rules.standard, 4);
    text(88, g_names[1], 32), moment(152, g_rules.daylightFrom), memcpy(b + 168, &g_rules.daylight, 4);
    text(172, g_names[2], 128);
    if (len) *G<u32>(len) = n;
    if (room < n) return ST_LENGTH_MISMATCH;
    memcpy(o, b, n);
    return ST_OK;
}
