#include "str.h"

#ifdef PORT
/* D150: strcpy/strncpy/strcat are __nonnull__ builtins to GCC, so a plain
 * `if (src == NULL)` on the parameter is optimised away as provably-dead.
 * Launder the pointer through an empty asm so the compiler cannot prove it
 * non-NULL and the guard survives (-Og elided it otherwise — verified in
 * the disassembly). */
static inline const void *ge_launder_ptr(const void *p) {
    __asm__("" : "+r"(p));
    return p;
}
#define GE_IS_NULL(p) (ge_launder_ptr(p) == NULL)
#endif

/* PORT: Rare's ctype helpers are file-local on PC. Only this file calls them,
 * and exported they collide with the C library's: a MinGW static link (the
 * SDL_GPU shader libraries pull in msvcrt's isalpha/isspace/toupper) refuses
 * the duplicates, and on Linux they replaced libc's for the whole process. */
#define PORT_STR_CTYPE static

/* PORT: the libc-named functions below are Rare's, not libc's (this strncpy
 * writes n+1 bytes for a short source, strtol is 32-bit). On an ELF build the
 * exe exported every one a shared library references, so they replaced libc's
 * for the whole process: the Vulkan loader/driver then overran the heap inside
 * SDL_CreateGPUDevice (glibc abort, Steam Deck renderer=gpu). Hidden keeps
 * them for the game's own calls and out of the dynamic symbol table. */
#if defined(__ELF__)
#define PORT_NOEXPORT __attribute__((visibility("hidden")))
#else
#define PORT_NOEXPORT
#endif

PORT_NOEXPORT char *strcpy(char *dst, const char *src) {
    unsigned char *ptr = dst;
#ifdef PORT
    /* D150: the watch briefing/objective pages assemble their text with
     * strcpy/strcat(buf, langGet(id)); langGet() returns NULL for a string
     * bank the PC menu flow never loaded (D129/D143), so a NULL src here
     * faults. Treat NULL as the empty string (blank text, not a crash) —
     * same philosophy as the D143 textRender/textMeasure NULL guards.
     * N64 langGet never returns NULL for these ids, so this is inert there. */
    if (GE_IS_NULL(src)) { if (!GE_IS_NULL(dst)) *ptr = '\0'; return dst; }
#endif
    while(*ptr++ = *src++);
    return dst;
}

PORT_NOEXPORT char *strncpy(char *dst, const char *src, size_t n) {
    unsigned char *ptr = dst;
#ifdef PORT
    if (GE_IS_NULL(src)) { while (n--) *ptr++ = '\0'; return dst; }  /* D150 */
#endif
#ifdef PORT
    /* exactly n bytes: the loop below pads one byte too many when src is shorter than n (ASan, a missing file's name) */
    while (n != 0 && (*ptr = *src) != '\0') { ptr++; src++; n--; }
    while (n != 0) { *ptr++ = '\0'; n--; }
#else
    while((*ptr++ = *src++)) { 
        if (--n == 0) {
            break;
        }
    }
    while(n--) {
        (*ptr++) = '\0';
    }
#endif
    return dst;
}

PORT_NOEXPORT char *strcat(char *dst, const char *src) {
    unsigned char *ptr = dst;
#ifdef PORT
    if (GE_IS_NULL(dst)) { return dst; }          /* D150 */
    if (GE_IS_NULL(src)) { return dst; }          /* D150 — see strcpy note */
#endif
    while (*ptr) { ptr++; };
    while(*ptr++ = *src++);
    return dst;
}

PORT_NOEXPORT int strcmp(const char* str1, const char* str2) {
    unsigned int var;
    unsigned char c1;
    unsigned char c2;
    while (TRUE) {
        var = c1 = *(str1++);
        if (var != (c2 = *str2)) {
            if (c1 < c2) {
                return -1;
            } else {
                return 1;
            }
        }
        if (c1 == '\0') {
            return 0;
        }
        str2++;
    }
}

PORT_NOEXPORT int strncmp(const char *str1, const char *str2, size_t n) {
    unsigned int var;
    unsigned char c1;
    unsigned char c2;
    while (TRUE) {
        if (n == 0) {
            return 0;
        }
        n--;
        var = c1 = *str1++;
        if (var != (c2 = *str2)) {
            if (c1 < c2) {
                return -1;
            } else {
                return 1;
            }
        }
        if (c1 == '\0') {
            return 0;
        }
        str2++;
    }
}

PORT_STR_CTYPE unsigned char toupper(unsigned char c) {
    if ((c >= 'a') && (c <= 'z')) {
        return ('A' + c - 'a');
    } else {
        return c;
    }
}

PORT_STR_CTYPE int isdigit(unsigned char c) {
    return ((c >= '0') && (c <= '9'));
}

PORT_STR_CTYPE int isalpha(unsigned char c) {
    return (((c >= 'a') && (c <= 'z')) || 
            ((c >= 'A') && (c <= 'Z')));
}

PORT_STR_CTYPE int isspace(unsigned char c) {
    return ((c == ' ') || (c == '\t') || (c == '\n') || (c == '\f') || (c == '\v'));
}

#define	ULONG_MAX 0xFFFFFFFFu /* the N64 limit: long is 64-bit on Linux x64 */
PORT_NOEXPORT long int strtol(const char *str, char **endptr, int base) {
    int neg;
    unsigned char *ptr;
    unsigned int cutoff;
    unsigned int cutlim;
    unsigned int accum;
    unsigned char c;
    unsigned char *before;
    int overflow;
    if ((base < 0) || (base == 1) || (base > 36)) {
        base = 10;
    }
    ptr = str;
    while (isspace(*ptr)) { ptr++; };
    if ((int)*ptr) {
        if (*ptr == '-') {
            neg = 1;
            ptr++;
        } else if (*ptr == '+') {
            neg = 0;
            ptr++;
        } else {
            neg = 0;
        }
        if (base == 16) {
            if ((ptr[0] == '0') && (toupper(ptr[1]) == 'X')) {
                ptr += 2;
            }
        }
        if (base == 0) {
            if (ptr[0] == '0') {
                if (toupper(ptr[1]) == 'X') {
                    ptr += 2;
                    base = 16;
                } else {                    
                    base = 8;
                }
            } else {
                base = 10;
            }
        }
        before = ptr;
        overflow = 0;
        accum = 0;
#if defined(PLATFORM_64BIT)
        /* LP64: ULONG_MAX is 64-bit, and its quotient truncated into the
         * unsigned int cutoff broke overflow detection. N64 long is 32 bits:
         * keep its cutoff (docs/port-ios/10-ripples.md C). */
        cutoff = 0xFFFFFFFFu / base;
        cutlim = 0xFFFFFFFFu % base;
#else
        cutoff = ULONG_MAX / base;
        cutlim = ULONG_MAX % base;
#endif
        for (; (int)(c = *ptr); ptr++) {
            if (isdigit(c)) {
                c -= '0';
            } else if (isalpha(c)) {
                c = (toupper(c) - ('A' - 0xA));
            } else {
                break;
            }
            if (c >= base) {
                break;
            }
            if ((accum > cutoff) || ((accum == cutoff) && ((unsigned int)c > cutlim))) {
                overflow = 1;
            } else {
                accum *= base;
                accum += (unsigned int)c;
            }
        }
        if (ptr != before) {
            if (endptr != NULL) {
                *endptr = ptr;
            }
            if (overflow) {
                return -1;
            }
            return (long) (s32) (neg ? -accum : accum); /* 32-bit result on every host */
        }
    }
    if (endptr != NULL) {
        *endptr = str;
    }
    return 0;
}
