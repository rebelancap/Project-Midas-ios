#include <stdarg.h>
#include <ultra64.h>
/* PORT: these declare functions this file called undeclared (implicit int on 64-bit) */
#include "libultra/libc/xstdio.h"
#include <string.h>
/*#include <stddef.h>*/

/* PORT: not exported, see PORT_NOEXPORT in src/str.c (this sprintf
 * replaced libc's for every shared library in the process) */
#if defined(__ELF__)
#define PORT_NOEXPORT __attribute__((visibility("hidden")))
#else
#define PORT_NOEXPORT
#endif



char *proutSprintf(char *dst, const char *src, size_t count) {
    return (char *) memcpy((u8 *) dst, (u8 *) src, count) + count;
}

PORT_NOEXPORT int sprintf(char *dst, const char *fmt, ...) {
    s32 written;
    va_list args;
    va_start(args, fmt);
    /* The donor's PORT arm passed &args (its xprintf.c takes a va_list *).
     * Midas builds port/src/printf_port.c instead, whose _Printf takes the
     * va_list itself: one form on every build. */
    written = _Printf(proutSprintf, dst, fmt, args);
    if (written >= 0) {
        dst[written] = 0;
    }
    return written-1;
}




