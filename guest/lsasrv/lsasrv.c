/* What schannel.dll asks of its LSA by lsasrv.dll's names, now that it lives in the program (guest/sspicli): a machine alone, in no domain. */
#include "../vindu.h"
typedef LONG NTSTATUS_;
NTSTATUS_ WINAPI LsaIQueryInformationPolicyTrusted(int what, void **o) { *o = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 256); return *o ? 0 : (NTSTATUS_)0xC0000017; }
void WINAPI LsaIFree_LSAPR_POLICY_INFORMATION(int what, void *p) { HeapFree(GetProcessHeap(), 0, p); }
NTSTATUS_ WINAPI LsaIRegisterPolicyChangeNotificationCallback(void *f, int what) { return 0; }
NTSTATUS_ WINAPI LsaISetTokenDacl(HANDLE h) { return 0; }
void WINAPI LsaIModifyPerformanceCounter(int what, int by) {}
void *__stdcall missing(const char *what) { vlog("lsasrv: %s is asked for, and is not there", what); return (void *)0xC00000BB; }
BOOL WINAPI DllMain(HINSTANCE i, DWORD why, LPVOID x) { return TRUE; }
