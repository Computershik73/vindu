// The power manager's notifications, which never come: Android looks after the phone's power and tells the app when it is to pause.
#include "../vindu.h"

extern "C" {
DWORD WINAPI PowerSettingRegisterNotification(LPCGUID, DWORD, HANDLE, void **h) {
    *h = reinterpret_cast<void *>(0x9037);
    return ERROR_SUCCESS;
}
DWORD WINAPI PowerSettingUnregisterNotification(void *) { return ERROR_SUCCESS; }
DWORD WINAPI PowerRegisterSuspendResumeNotification(DWORD, HANDLE, void **h) {
    *h = reinterpret_cast<void *>(0x9037);
    return ERROR_SUCCESS;
}
DWORD WINAPI PowerUnregisterSuspendResumeNotification(void *) { return ERROR_SUCCESS; }
}
extern "C" int WINAPI PowerDeterminePlatformRoleEx(ULONG) { return 2; }  // PlatformRoleMobile
extern "C" int WINAPI PowerDeterminePlatformRole() { return 2; }
extern "C" {
LONG WINAPI CallNtPowerInformation(int, PVOID, ULONG, PVOID, ULONG) { return 0xC00000BB; }
DWORD WINAPI PowerReadDCValue(HKEY, const GUID *, const GUID *, const GUID *, PULONG, LPBYTE, LPDWORD) { return ERROR_FILE_NOT_FOUND; }
DWORD WINAPI PowerGetActiveScheme(HKEY, GUID **) { return ERROR_FILE_NOT_FOUND; }
DWORD WINAPI PowerWriteDCValueIndex(HKEY, const GUID *, const GUID *, const GUID *, DWORD) { return ERROR_ACCESS_DENIED; }
DWORD WINAPI PowerWriteACValueIndex(HKEY, const GUID *, const GUID *, const GUID *, DWORD) { return ERROR_ACCESS_DENIED; }
BOOLEAN WINAPI GetPwrCapabilities(void *caps) { return FALSE; }
}
