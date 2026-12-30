/* Windows Runtime classes of the phone's own DLLs, made through combase as every app makes them. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define CINTERFACE
#include <windows.h>
#include <initguid.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.globalization.h>
#include <windows.data.json.h>

typedef __x_ABI_CWindows_CGlobalization_CICalendar Calendar;
typedef __x_ABI_CWindows_CData_CJson_CIJsonObjectStatics JsonStatics;
typedef __x_ABI_CWindows_CData_CJson_CIJsonObject JsonObject;
typedef __x_ABI_CWindows_CData_CJson_CIJsonValue JsonValue;

int _fltused;
const IID IID___x_ABI_CWindows_CGlobalization_CICalendar = {0xca30221d, 0x86d9, 0x40fb, {0xa2, 0x6b, 0xd4, 0x4e, 0xb7, 0xcf, 0x08, 0xea}};
const IID IID___x_ABI_CWindows_CData_CJson_CIJsonObjectStatics = {0x2289f159, 0x54de, 0x45d8, {0xab, 0xcc, 0x22, 0x60, 0x3f, 0xa0, 0x66, 0xa0}};

static HANDLE out;
static void put(const char *s) {
    DWORD n = 0, w;
    while (s[n]) n++;
    WriteFile(out, s, n, &w, NULL);
}
static void puth(const char *what, DWORD v) {
    static const char d[] = "0123456789abcdef";
    char b[12];
    int i;
    for (i = 0; i < 8; i++) b[i] = d[v >> (28 - 4 * i) & 15];
    b[8] = '\n'; b[9] = 0;
    put(what); put(b);
}
static void putw(const char *what, HSTRING s) {
    char b[400];
    UINT32 n;
    const WCHAR *p = WindowsGetStringRawBuffer(s, &n);
    int k = WideCharToMultiByte(CP_UTF8, 0, p, n, b, sizeof b - 2, NULL, NULL);
    b[k] = '\n'; b[k + 1] = 0;
    put(what); put(b);
}
static HSTRING str(const WCHAR *s) {
    HSTRING h = NULL;
    UINT32 n = 0;
    while (s[n]) n++;
    WindowsCreateString(s, n, &h);
    return h;
}
void start(void) {
    HRESULT hr;
    IInspectable *o = NULL;
    Calendar *c = NULL;
    JsonStatics *js = NULL;
    JsonObject *jo = NULL;
    HSTRING s = NULL;
    INT32 year = 0;
    int good = 0;
    out = GetStdHandle(STD_OUTPUT_HANDLE);
    hr = RoInitialize(RO_INIT_MULTITHREADED);
    puth("RoInitialize: ", hr);
    hr = RoActivateInstance(str(L"Windows.Globalization.Calendar"), &o);
    puth("Windows.Globalization.Calendar: ", hr);
    if (SUCCEEDED(hr)) {
        IInspectable_QueryInterface(o, &IID___x_ABI_CWindows_CGlobalization_CICalendar, (void **)&c);
        c->lpVtbl->get_Year(c, &year);
        puth("year (hex): ", year);
        if (SUCCEEDED(c->lpVtbl->YearAsString(c, &s))) putw("year: ", s);
        if (SUCCEEDED(c->lpVtbl->MonthAsFullSoloString(c, &s))) putw("month: ", s);
        if (SUCCEEDED(c->lpVtbl->DayOfWeekAsFullSoloString(c, &s))) putw("day: ", s), good++;
    }
    hr = RoGetActivationFactory(str(L"Windows.Data.Json.JsonObject"), &IID___x_ABI_CWindows_CData_CJson_CIJsonObjectStatics, (void **)&js);
    puth("Windows.Data.Json.JsonObject: ", hr);
    if (SUCCEEDED(hr)) {
        hr = js->lpVtbl->Parse(js, str(L"{\"name\":\"\x0412\x0438\x043d\x0434\x0443\",\"pi\":3.25}"), &jo);
        puth("Parse: ", hr);
        if (SUCCEEDED(hr)) {
            double pi = 0;
            if (SUCCEEDED(jo->lpVtbl->GetNamedString(jo, str(L"name"), &s))) putw("name: ", s);
            jo->lpVtbl->GetNamedNumber(jo, str(L"pi"), &pi);
            if (pi == 3.25) put("a double came back whole\n"), good++;
        }
    }
    ExitProcess(good == 2 ? 6 : 1);
}
