// Which package of those that the app depends on has the resources of a name ("Microsoft.UI.Xaml.2.4"). MrmCoreR.dll asks the repository of the
// installed apps for it, a service (StateRepository); core/nt/pe.cpp leads its question here. The app's own list has the answer.
#include "../vindu.h"
#include <appmodel.h>

struct Text { virtual void a() = 0; virtual void b() = 0; virtual void c() = 0; virtual BOOL set(PCWSTR s, void *status) = 0; };  // what it takes a string into

extern "C" BOOL WINAPI VinduPackageOf(PCWSTR app, PCWSTR name, void *status, Text *out) {
    if (!name) return TRUE;  // whether the app's folders are there: package.cpp makes them
    static decltype(&GetCurrentPackageInfo) packages;  // (not in the kit's onecore.lib)
    if (!packages) packages = reinterpret_cast<decltype(packages)>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetCurrentPackageInfo"));
    UINT32 size = 0, count = 0;
    if (!packages || packages(PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT, &size, nullptr, &count) != ERROR_INSUFFICIENT_BUFFER) return FALSE;
    BYTE *b = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, size));
    BOOL found = FALSE;
    if (b && packages(PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT, &size, b, &count) == ERROR_SUCCESS) {
        const PACKAGE_INFO *p = reinterpret_cast<const PACKAGE_INFO *>(b);
        for (UINT32 i = 0; i < count && !found; i++)
            if (CompareStringOrdinal(p[i].packageId.name, -1, name, -1, TRUE) == CSTR_EQUAL) found = out->set(p[i].packageFullName, status);
    }
    if (b) HeapFree(GetProcessHeap(), 0, b);
    if (!found) vlog("vindurt: the app has no package %S to take resources from", name);
    return found;
}
