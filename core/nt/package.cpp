// What KernelBase knows of the package a process belongs to: a container of sections ("ARI8") whose address is in the process's
// parameters. Of its sections two are here, DEPG, the package graph (the app's own package and,
// after it, the frameworks it needs), and RESP, the names it goes by.
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>

#include "nt.h"

namespace {
std::string attribute(const std::string& tag, const char* name) {
    size_t i = 0;
    std::string n = std::string(name) + "=";
    while ((i = tag.find(n, i)) != std::string::npos) {
        if (i && strchr(" \t\r\n", tag[i - 1]) && i + n.size() < tag.size()) {
            char q = tag[i + n.size()];
            size_t e = tag.find(q, i + n.size() + 1);
            if ((q == '"' || q == '\'') && e != std::string::npos) return tag.substr(i + n.size() + 1, e - i - n.size() - 1);
        }
        i += n.size();
    }
    return "";
}
std::string plain(std::string s) {  // of an XML attribute
    static const char* const what[][2] = {{"&quot;", "\""}, {"&apos;", "'"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&amp;", "&"}};
    for (auto& w : what)
        for (size_t i; (i = s.find(w[0])) != std::string::npos;) s.replace(i, strlen(w[0]), w[1]);
    return s;
}
struct Bytes : std::string {
    void u16_(u32 v) { append(reinterpret_cast<const char*>(&v), 2); }
    void u32_(u32 v) { append(reinterpret_cast<const char*>(&v), 4); }
    void text(const wstr& s) { append(reinterpret_cast<const char*>(s.c_str()), s.size() * 2 + 2); }
    void pad() { while (size() & 3) push_back(0); }
};
}  // namespace

struct Package {
    wstr full, path;           // <name>_<version>_<architecture>_<resource id>_<publisher's id>; C:\\...
    std::vector<wstr> part;    // the five of them
    u32 v[4] = {};
    std::string xml, publisher = "CN=unknown";
    bool framework = false;
};
static bool read(const wstr& full, const wstr& path, Package* o) {
    o->full = full, o->path = path;
    o->part.assign(1, wstr());
    for (char16_t c : full)
        if (c == u'_') o->part.emplace_back();
        else o->part.back() += c;
    if (o->part.size() != 5) return false;
    std::string inC = narrow(path.substr(std::min<size_t>(3, path.size())));  // without "C:\\"
    std::replace(inC.begin(), inC.end(), '\\', '/');
    u64 from, length;
    int fd = hostOpen(hostFile(inC + "/AppxManifest.xml"), O_RDONLY, &from, &length);
    if (fd >= 0) {
        o->xml.resize(length);
        pread64(fd, &o->xml[0], length, from);
        close(fd);
    }
    size_t i = o->xml.find("<Identity"), e = i == std::string::npos ? i : o->xml.find('>', i);
    if (e != std::string::npos) o->publisher = plain(attribute(o->xml.substr(i, e - i), "Publisher"));
    int n = 0;
    for (char16_t c : o->part[1])
        if (c == u'.') n = n < 3 ? n + 1 : 3;
        else o->v[n] = o->v[n] * 10 + (c - u'0');
    return true;
}
static void entry(const Package& k, Bytes* d) {
    std::string arch = narrow(lower(k.part[2]));
    wstr pub = wide(k.publisher.c_str());
    Bytes p;  // the package's identity
    p.u32_(0);
    p.u32_(k.framework);  // properties: 1 a framework, 2 resources, 4 a bundle, 0x10000 in development
    p.u32_(k.v[3] | k.v[2] << 16);
    p.u32_(k.v[1] | k.v[0] << 16);
    p.u32_(arch == "arm" ? 5 : arch == "x86" ? 0 : arch == "x64" ? 9 : 11);
    p.u16_(k.part[0].size() * 2 + 2);
    p.u16_(k.part[4].size() * 2 + 2);
    p.u32_(pub.size() * 2 + 2);
    p.u16_(k.part[3].empty() ? 0 : k.part[3].size() * 2 + 2);
    p.u16_(k.full.size() * 2 + 2);
    p.text(k.part[0]);
    p.text(k.part[4]);
    p.text(pub);
    if (!k.part[3].empty()) p.text(k.part[3]);
    p.text(k.full);
    p.pad();
    u32 size = p.size(), at = d->size();
    memcpy(&p[0], &size, 4);
    d->u32_(0);
    d->u16_(k.path.size() * 2 + 2);
    d->u16_(0);
    d->append(p);
    d->text(k.path);
    d->pad();
    size = d->size() - at;
    memcpy(&(*d)[at], &size, 4);
}
// The libraries that a manifest asks for, as they are installed: the newest for ARM of each name.
static void dependencies(const Package& of, std::vector<Package>* out) {
    static const char folder[] = "Programs/WindowsApps";
    std::vector<std::string> there = hostList(folder);
    for (size_t i = 0; (i = of.xml.find("<PackageDependency", i)) != std::string::npos; i++) {
        std::string tag = of.xml.substr(i, of.xml.find('>', i) - i), name = narrow(lower(wide(attribute(tag, "Name").c_str())));
        if (name.empty()) continue;
        Package best;
        bool any = false;
        for (const std::string& f : there) {
            std::string low = narrow(lower(wide(f.c_str())));
            if (low.compare(0, name.size() + 1, name + "_") || (low.find("_arm_") == std::string::npos && low.find("_neutral_") == std::string::npos)) continue;
            Package p;
            if (!read(wide(f.c_str()), u"C:\\Programs\\WindowsApps\\" + wide(f.c_str()), &p) || p.xml.empty()) continue;
            if (!any || std::lexicographical_compare(best.v, best.v + 4, p.v, p.v + 4)) best = p, any = true;
        }
        if (!any) { logf("vindu: the app needs %s, which is not here", attribute(tag, "Name").c_str()); continue; }
        best.framework = true;
        bool had = false;
        for (const Package& p : *out) had |= p.full == best.full;
        if (!had) out->push_back(best);
    }
}
// Classes of the package's own DLLs: what an installation writes down of its manifest.
static void classes(const Package& p) {
    for (size_t i = 0; (i = p.xml.find("<InProcessServer>", i)) != std::string::npos; i++) {
        std::string s = p.xml.substr(i, p.xml.find("</InProcessServer>", i) - i);
        size_t a = s.find("<Path>"), b = s.find("</Path>");
        if (a == std::string::npos || b == std::string::npos) continue;
        std::string dll = narrow(p.path) + "\\" + plain(s.substr(a + 6, b - a - 6));
        std::replace(dll.begin(), dll.end(), '/', '\\');
        for (size_t k = 0; (k = s.find("<ActivatableClass", k)) != std::string::npos; k++) {
            std::string tag = s.substr(k, s.find('>', k) - k), id = attribute(tag, "ActivatableClassId"), model = attribute(tag, "ThreadingModel");
            std::string key = "\\Registry\\Machine\\SOFTWARE\\Microsoft\\WindowsRuntime\\ActivatableClassId\\" + id;
            registrySetDword(key.c_str(), "ActivationType", 0);
            registrySetString(key.c_str(), "DllPath", dll.c_str());
            registrySetDword(key.c_str(), "Threading", model == "STA" ? 1 : model == "MTA" ? 2 : 0);
            registrySetDword(key.c_str(), "TrustLevel", 0);
        }
    }
}

std::vector<wstr> g_packageDirs;  // where the program's DLLs are looked for before System32

gva packageGraph(const wstr& full, const wstr& path) {
    Package app;
    if (!read(full, path, &app)) return 0;
    std::vector<Package> all = {app};
    dependencies(app, &all);
    for (const Package& p : all) {
        classes(p);
        g_packageDirs.push_back(p.path);
    }
    const std::string& xml = app.xml;
    const std::vector<wstr>& part = app.part;

    // The same for whoever asks the registry, as an installation leaves it there.
    extern u8 g_containerSid[40];
    std::string name = plain(attribute(xml.substr(std::min(xml.size(), xml.find("<uap:VisualElements"))), "DisplayName"));
    std::string root = "SOFTWARE\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\";
    const std::string repository = root;
    for (std::string hive : {"\\Registry\\Machine\\", "\\Registry\\User\\S-1-5-21-2702878673-795188819-444038987-2781\\"}) {
        root = repository;
        std::string k = hive + root + "Packages\\" + narrow(full);
        registrySetString(k.c_str(), "PackageID", narrow(full).c_str());
        registrySetString(k.c_str(), "PackageRootFolder", narrow(path).c_str());
        registrySetString(k.c_str(), "DisplayName", name.c_str());
        registrySet(k.c_str(), "PackageSid", 3, g_containerSid, 40);
        for (const Package& p : all)  // where the libraries are: their resources are looked for by this
            if (p.framework) {
                std::string of = hive + root + "Packages\\" + narrow(p.full);
                registrySetString(of.c_str(), "PackageID", narrow(p.full).c_str());
                registrySetString(of.c_str(), "PackageRootFolder", narrow(p.path).c_str());
                registrySetDword(of.c_str(), "Flags", 0);
            }
        u64 tested = 0x000A00003AD70000ull, when = 0x01D50000'00000000ull;
        registrySet(k.c_str(), "OSMaxVersionTested", 11, &tested, 8);
        registrySetDword(k.c_str(), "Flags", 0);
        k = hive + root + "Families\\" + narrow(part[0] + u"_" + part[4]);
        registrySetDword(k.c_str(), "Flags", 0);
        registrySet((k + "\\" + narrow(full)).c_str(), "InstallTime", 11, &when, 8);
        // The container's own piece of the registry.
        std::string family = narrow(part[0] + u"_" + part[4]);
        root = "SOFTWARE\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\";
        registrySetString((hive + root + "Storage\\" + family).c_str(), "Moniker", family.c_str());
        registrySetString((hive + root + "Storage\\" + family + "\\Software").c_str(), "Moniker", family.c_str());
        std::string sid = "S-1-15";
        for (int i = 0; i < 8; i++) sid += "-" + std::to_string(reinterpret_cast<const u32*>(g_containerSid + 8)[i]);
        registrySetString((hive + root + "Mappings\\" + sid).c_str(), "Moniker", family.c_str());  // (its certificates are looked for by this)
        registrySetString((hive + root + "Mappings\\" + sid).c_str(), "DisplayName", name.c_str());
        // Its application data: the state name by which changes of it are announced (CreateStateChangeNotification wants it).
        root = "SOFTWARE\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\SystemAppData\\";
        u64 changes = 0x41C64E6DA0000FFFull;
        registrySet((hive + root + family + "\\PSR").c_str(), "WnfStateName", 3, &changes, 8);
    }

    // The folders of its data, which an installation makes.
    for (const char* f : {"AC", "AppData", "LocalCache", "LocalState", "RoamingState", "Settings", "SystemAppData", "TempState"})
        makeFolder("Data/Users/DefApps/AppData/Local/Packages/" + narrow(part[0] + u"_" + part[4]) + "/" + f);
    makeFolder("Data/Users/DefApps/AppData/Local/Temp");
    extern std::string g_vaultFile;
    g_vaultFile = hostFile("Data/Users/DefApps/AppData/Local/Packages/" + narrow(part[0] + u"_" + part[4]) + "/SystemAppData") + "/vault.dat";

    // The user, whose hive no package brings: where the folders are.
    std::string user = "\\Registry\\User\\S-1-5-21-2702878673-795188819-444038987-2781\\", shell = user + "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders";
    static const char* const folders[][2] = {{"AppData", "APPDATA\\Roaming"}, {"Local AppData", "APPDATA\\Local"}, {"Cache", "APPDATA\\Local\\Microsoft\\Windows\\INetCache"},
        {"Cookies", "APPDATA\\Local\\Microsoft\\Windows\\INetCookies"}, {"History", "APPDATA\\Local\\Microsoft\\Windows\\History"},
        {"Personal", "Documents"}, {"My Music", "Music"}, {"My Pictures", "Pictures"}, {"My Video", "Videos"}, {"Desktop", "Desktop"}};
    for (auto& f : folders) {
        wstr v = wide((std::string("C:\\Data\\Users\\DefApps\\") + f[1]).c_str());
        registrySet(shell.c_str(), f[0], 2, v.c_str(), v.size() * 2 + 2);
    }
    // No proxy, and none to be looked for (WinINet would ask the network for "wpad" first of all): {?, how often changed, 1 straight, no names, ...}.
    u32 straight[14] = {0x46, 1, 1};
    const std::string internet = "\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Internet Settings";  // (a phone has them for all its users)
    for (const char* v : {"DefaultConnectionSettings", "SavedLegacySettings"}) registrySet((internet + "\\Connections").c_str(), v, 3, straight, sizeof straight);
    registrySetDword(internet.c_str(), "ProxyEnable", 0);
    registrySetDword(internet.c_str(), "AutoDetect", 0);
    // Classes that live by the shell in Windows and are vindurt's own here (guest/vindurt, DllGetActivationFactory).
    for (const char* c : {"Windows.UI.ViewManagement.StatusBar", "Windows.UI.ViewManagement.InputPane", "Windows.System.Display.DisplayRequest", "Windows.UI.Core.SystemNavigationManager", "Windows.Phone.UI.Input.HardwareButtons", "Windows.Devices.Sensors.Accelerometer", "Windows.Devices.Sensors.Gyrometer",
                          "Windows.Devices.Sensors.Compass", "Windows.Devices.Sensors.Inclinometer", "Windows.Devices.Sensors.LightSensor",
                          "Windows.Devices.Sensors.OrientationSensor", "Windows.Devices.Sensors.SimpleOrientationSensor", "Windows.Devices.Sensors.Magnetometer",
                          "Windows.Devices.Sensors.Altimeter", "Windows.Devices.Sensors.Barometer",
                          "Windows.ApplicationModel.Background.BackgroundExecutionManager", "Windows.ApplicationModel.Background.BackgroundTaskBuilder",
                          "Windows.ApplicationModel.Background.BackgroundTaskRegistration", "Windows.ApplicationModel.Background.SystemTrigger",
                          "Windows.ApplicationModel.Background.SystemCondition", "Windows.ApplicationModel.Background.TimeTrigger",
                          "Windows.ApplicationModel.Background.MaintenanceTrigger", "Windows.UI.Notifications.TileUpdateManager",
                          "Windows.UI.Notifications.BadgeUpdateManager", "Windows.UI.Notifications.ToastNotificationManager",
                          "Windows.Networking.Connectivity.NetworkInformation", "Windows.Security.Credentials.PasswordVault", "Windows.Security.Credentials.PasswordCredential"})
    {
        std::string k = std::string("\\Registry\\Machine\\SOFTWARE\\Microsoft\\WindowsRuntime\\ActivatableClassId\\") + c;
        registrySetString(k.c_str(), "DllPath", "C:\\Windows\\System32\\vindurt.dll");
        registrySetDword(k.c_str(), "Threading", 0);  // any: they are not to be made elsewhere and reached by a proxy
        registrySetDword(k.c_str(), "TrustLevel", 0);
    }
    // The phone has a DLL of its own for the list of sound devices, over Windows' one; here it is all guest/mmdevapi's.
    registrySetString("\\Registry\\Machine\\SOFTWARE\\Classes\\CLSID\\{BCDE0395-E52F-467C-8E3D-C4579291692E}\\InProcServer32", "", "C:\\Windows\\System32\\MMDevAPI.dll");
    registrySetString("\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\S-1-5-21-2702878673-795188819-444038987-2781",
                      "ProfileImagePath", "C:\\Data\\Users\\DefApps");

    Bytes d;  // the graph
    d.u32_(0x47504544);  // DEPG
    d.u32_(0);
    d.u32_(0);
    d.u32_(all.size());
    for (const Package& p : all) entry(p, &d);
    u32 size = d.size();
    memcpy(&d[4], &size, 4);

    Bytes r;  // the texts of the app's own package, which Windows.ApplicationModel.Package gives out: RESP
    std::string properties = xml.substr(std::min(xml.size(), xml.find("<Properties")));
    static const char* const texts[] = {"DisplayName", "PublisherDisplayName", "Description", "Logo"};  // 1 to 4
    r.u32_(0x50534552);
    r.u32_(0);
    r.u16_(0);  // of which package of the graph
    r.u16_(4);
    r.u32_(0);
    for (int i = 0; i < 4; i++) {
        size_t from = properties.find(std::string("<") + texts[i] + ">"), to = properties.find("</", from);
        std::string t;
        if (from != std::string::npos && to != std::string::npos) t = plain(properties.substr(from + strlen(texts[i]) + 2, to - from - strlen(texts[i]) - 2));
        // As MrmCoreR reads it: what it is, the size of it all, qualifiers, the size of the text. 0x100 the text itself, 0x200 its name in resources.pri.
        u32 what = 0x100;
        if (i < 3 && !t.compare(0, 12, "ms-resource:")) {
            t = t.substr(12), what = 0x200;
            if (!t.compare(0, 2, "//")) t = t.substr(std::min(t.size(), t.find('/', 2)));
            t = t[0] == '/' ? t.substr(1) : "Resources/" + t;
        }
        wstr w = wide(t.c_str());
        u32 n = w.size() * 2 + 2;
        r.u32_(12 + 8 + n);
        r.u16_(i + 1);
        r.u16_(1);
        r.u16_(8 + n);
        r.u16_(0);
        r.u16_(what);
        r.u16_(8 + n);
        r.u16_(0);
        r.u16_(n);
        r.text(w);
        r.pad();
    }
    size = r.size();
    memcpy(&r[4], &size, 4);

    Bytes b;
    const u32 first = 0x10 + 12 + 16;
    u32 total = first + d.size() + r.size();
    b.u32_(0x38495241);  // ARI8
    b.u32_(0);
    b.u32_(total);
    b.u32_(0);
    b.u32_(0);  // the sections: -, the end, their count; {name, place}
    b.u32_(total);
    b.u32_(2);
    b.u32_(0x47504544);
    b.u32_(first);
    b.u32_(0x50534552);
    b.u32_(first + d.size());
    b.append(d);
    b.append(r);
    gva at = vmReserve(0, (total + 0xFFFF) & ~0xFFFFu, PG_RW, MEM_MAPPED_, false, false);
    vmCommit(at, (total + 0xFFF) & ~0xFFFu, PG_RW);
    memcpy(G<void>(at), b.data(), b.size());
    return at;
}
