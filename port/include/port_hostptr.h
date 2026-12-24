/**
 * PORT_IS_HOST_ADDR(v): is this 32-bit word a real host pointer, as opposed to
 * an N64 segment word (0x0Sxxxxxx) or a file offset?
 *
 * On PC, everything a display-list word or a u32 field can point at lives in
 * [0x10000000, 0x80000000): the exe image is based at 0x10000000, both arenas
 * and the ROM mapping are pinned inside the window (pcsched.c, romdata.c), and
 * the allocators exit when they cannot get an address there. The upper bound is
 * what makes a 64-bit process safe: a pointer in the window survives the
 * truncation to a u32 (or s32) word and zero-extends back to itself. A 32-bit
 * build keeps only the lower bound, as before. See
 * docs/port/sdl3-x64-migration.md section 1.4.
 *
 * PORT_IS_HOST_ADDR32(p): the same test for a real pointer, before it is
 * written into a 32-bit slot.
 *
 * The original Xbox can't follow that rule: the XBE base is forced to
 * 0x00010000, so the whole image (assets and static buffers) overlaps the N64
 * segment 0/1 word range. There the test is "above 0x10000000 OR inside the
 * image" (xbox_sys.c reads the image size from the XBE header at boot). Heap
 * allocations never hold display-list data, and every other display-list
 * allocation goes through the arenas. See docs/port/xbox-port.md.
 *
 * 64-bit hosts (PLATFORM_64BIT; macOS/iOS arm64): every arena, the ROM and
 * the dedicated mappings are committed inside the guest window
 * (guestmem.h), whose base has zero low 32 bits, so a pointer into them keeps
 * the same low word (>= 0x10000000) as on x86. Anything else the process
 * owns (exe .data/.bss, libc heap, stacks) lives above 4 GiB, so a full-width
 * value > 0xffffffff is always a live host pointer, never a segment word.
 * The test is therefore "value > 0xffffffff, OR low 32 bits >= 0x10000000"
 * (docs/port-ios/01-memory-and-assets.md section 7 step 3). It only sees a
 * truncated word's low 32 bits, and a truncated pointer from OUTSIDE the
 * window is not recoverable here; that is the rule-4 class.
 */
#ifndef PORT_HOSTPTR_H
#define PORT_HOSTPTR_H

#include <stdint.h>

#ifdef GE_XBOX
#ifdef __cplusplus
extern "C" {
#endif
int portXboxIsHostAddr(unsigned int v);
#ifdef __cplusplus
}
#endif
#define PORT_IS_HOST_ADDR(v) (portXboxIsHostAddr((unsigned int) (v)))
#define PORT_IS_HOST_ADDR32(p) (portXboxIsHostAddr((unsigned int) (uintptr_t) (p)))
#elif defined(PLATFORM_64BIT)
/* Apple arm64: must stay ahead of upstream's UINTPTR_MAX arm below. */
#include "guestmem.h"
#define PORT_IS_HOST_ADDR(v) \
    ((uintptr_t) (v) > (uintptr_t) 0xffffffffu || \
     (unsigned int) (uintptr_t) (v) >= 0x10000000u)
/* "May this real pointer be stored in a 32-bit slot?": only when GUEST_PTR()
 * can rebuild it, so inside the guest window. Exe statics, malloc and stack
 * pointers are live host pointers but fail this test. */
#define PORT_IS_HOST_ADDR32(p) (GUEST_IN_WINDOW(p) && GUEST_ADDR(p) >= 0x10000000u)
#elif UINTPTR_MAX > 0xFFFFFFFFu
#define PORT_IS_HOST_ADDR(v) ((uintptr_t) (v) >= 0x10000000u && (uintptr_t) (v) < 0x80000000u)
#define PORT_IS_HOST_ADDR32(p) PORT_IS_HOST_ADDR((uintptr_t) (p))
#else
/* 32-bit: every pointer already fits a u32 word, and the stack and malloc
 * results sit above 2 GB on Linux, so only the old lower bound applies. */
#define PORT_IS_HOST_ADDR(v) ((unsigned int) (v) >= 0x10000000u)
#define PORT_IS_HOST_ADDR32(p) PORT_IS_HOST_ADDR((uintptr_t) (p))
#endif

#endif
