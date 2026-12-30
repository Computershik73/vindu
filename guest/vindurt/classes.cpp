// The WinRT classes that vindurt.dll has in place of the system's: those that live by a service or the shell of a phone.
// core/nt/package.cpp leads their registrations here.
#include "rt.h"
#include <windows.devices.sensors.h>
#include <windows.system.display.h>

IActivationFactory *newStatusBarFactory();  // statusbar.cpp
IActivationFactory *newBackFactory();       // back.cpp
IActivationFactory *newInputPaneFactory();  // inputpane.cpp
IActivationFactory *newBackgroundFactory(LPCWSTR name);  // background.cpp
IActivationFactory *newNotificationFactory(LPCWSTR name);  // notifications.cpp
IActivationFactory *newNetworkFactory();    // network.cpp
IActivationFactory *newVaultFactory(bool vault);  // vault.cpp

// Sensors: a phone may lack any of them, and then GetDefault gives null. (Android's own are still to be led here.)
namespace DS = ABI::Windows::Devices::Sensors;
MIDL_INTERFACE("00000000-0000-0000-0000-000000000000")
IDefaultStatics : public IInspectable { virtual HRESULT STDMETHODCALLTYPE GetDefault(void **sensor) = 0; };  // what the statics of all of them look like

class NoSensor final : public IActivationFactory, public IDefaultStatics {
    LONG refs = 1;
public:
    INSPECTABLE(L"Windows.Devices.Sensors.Sensor")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(IActivationFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<IActivationFactory *>(this);
        else if (i == __uuidof(DS::IAccelerometerStatics) || i == __uuidof(DS::IGyrometerStatics) || i == __uuidof(DS::ICompassStatics) ||
                 i == __uuidof(DS::IInclinometerStatics) || i == __uuidof(DS::ILightSensorStatics) || i == __uuidof(DS::IOrientationSensorStatics) ||
                 i == __uuidof(DS::ISimpleOrientationSensorStatics) || i == __uuidof(DS::IMagnetometerStatics) || i == __uuidof(DS::IAltimeterStatics) ||
                 i == __uuidof(DS::IBarometerStatics)) *o = static_cast<IDefaultStatics *>(this);
        else return refuse("NoSensor", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP GetDefault(void **sensor) override { *sensor = nullptr; return S_OK; }
};

// Windows.System.Display.DisplayRequest: the screen is not to go off while a film runs. Android is asked for it.
class ScreenOn final : public ABI::Windows::System::Display::IDisplayRequest {
    LONG refs = 1, mine = 0;
    static LONG all;
    void change(LONG by) {
        LONG now = InterlockedAdd(&all, by);
        InterlockedAdd(&mine, by);
        if (now == 0 || (by > 0 && now == by)) NtVinduTell(6, now > 0, 0);
    }
public:
    ~ScreenOn() { if (mine) change(-mine); }
    INSPECTABLE(L"Windows.System.Display.DisplayRequest")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i != __uuidof(ABI::Windows::System::Display::IDisplayRequest) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse("ScreenOn", i);
        *o = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP RequestActive() override { change(1); return S_OK; }
    STDMETHODIMP RequestRelease() override {
        if (mine <= 0) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
        change(-1);
        return S_OK;
    }
};
LONG ScreenOn::all;
class ScreenOnFactory final : public IActivationFactory {
    LONG refs = 1;
public:
    INSPECTABLE(L"Windows.System.Display.DisplayRequest")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i != __uuidof(IActivationFactory) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse("ScreenOnFactory", i);
        *o = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = new ScreenOn; return S_OK; }
};

STDAPI DllGetActivationFactory(HSTRING name, IActivationFactory **f) {
    static const WCHAR sensors[] = L"Windows.Devices.Sensors.", background[] = L"Windows.ApplicationModel.Background.", notifications[] = L"Windows.UI.Notifications.";
    auto under = [](LPCWSTR n, const WCHAR *space, int length) { return CompareStringOrdinal(n, min(lstrlenW(n), length), space, length, FALSE) == CSTR_EQUAL; };
    LPCWSTR n = WindowsGetStringRawBuffer(name, nullptr);
    *f = nullptr;
    if (!lstrcmpW(n, L"Windows.UI.ViewManagement.StatusBar")) *f = newStatusBarFactory();
    else if (!lstrcmpW(n, L"Windows.UI.ViewManagement.InputPane")) *f = newInputPaneFactory();
    else if (!lstrcmpW(n, L"Windows.System.Display.DisplayRequest")) *f = new ScreenOnFactory;
    else if (!lstrcmpW(n, L"Windows.UI.Core.SystemNavigationManager") || !lstrcmpW(n, L"Windows.Phone.UI.Input.HardwareButtons")) *f = newBackFactory();
    else if (!lstrcmpW(n, L"Windows.Networking.Connectivity.NetworkInformation")) *f = newNetworkFactory();
    else if (!lstrcmpW(n, L"Windows.Security.Credentials.PasswordVault")) *f = newVaultFactory(true);
    else if (!lstrcmpW(n, L"Windows.Security.Credentials.PasswordCredential")) *f = newVaultFactory(false);
    else if (under(n, background, ARRAYSIZE(background) - 1)) *f = newBackgroundFactory(n + ARRAYSIZE(background) - 1);
    else if (under(n, notifications, ARRAYSIZE(notifications) - 1)) *f = newNotificationFactory(n + ARRAYSIZE(notifications) - 1);
    else if (under(n, sensors, ARRAYSIZE(sensors) - 1)) *f = new NoSensor;
    return *f ? S_OK : CLASS_E_CLASSNOTAVAILABLE;
}
STDAPI DllCanUnloadNow() { return S_FALSE; }
