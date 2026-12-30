/* As guest/lsasrv: the machine's list of accounts, which is none. */
#include "../vindu.h"
BOOLEAN WINAPI SampUsingDsData(void) { return FALSE; }
void *__stdcall missing(const char *what) { vlog("samsrv: %s is asked for, and is not there", what); return (void *)0xC00000BB; }
BOOL WINAPI DllMain(HINSTANCE i, DWORD why, LPVOID x) { return TRUE; }
