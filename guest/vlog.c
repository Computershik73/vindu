#include <stdarg.h>
#include "vindu.h"
int __cdecl _vsnprintf(char *, size_t, const char *, va_list);
void __cdecl vlog(const char *fmt, ...) {
    char b[600];
    va_list a;
    va_start(a, fmt);
    b[0] = 0;
    _vsnprintf(b, sizeof b - 1, fmt, a);
    va_end(a);
    b[sizeof b - 1] = 0;
    NtVinduLog(b);
}
int _fltused;

/* Division of whole numbers, which the compiler calls for (an old processor has no instruction for it): the divisor comes first; the quotient
   goes back in r0 and the rest in r1. */
unsigned __int64 __rt_udiv(unsigned by, unsigned n) {
    unsigned q = 0, r = 0;
    int i;
    if (!by) RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO, 0, 0, NULL);
    for (i = 31; i >= 0; i--) {
        r = r << 1 | (n >> i & 1);
        if (r >= by) r -= by, q |= 1u << i;
    }
    return (unsigned __int64)r << 32 | q;
}
__int64 __rt_sdiv(int by, int n) {
    unsigned __int64 a = __rt_udiv(by < 0 ? 0u - by : by, n < 0 ? 0u - n : n);
    int q = (int)(unsigned)a, r = (int)(unsigned)(a >> 32);
    if ((by < 0) != (n < 0)) q = -q;
    if (n < 0) r = -r;
    return (__int64)((unsigned __int64)(unsigned)r << 32 | (unsigned)q);
}
