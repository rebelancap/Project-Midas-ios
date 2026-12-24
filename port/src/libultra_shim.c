/**
 * PC libultra shim — docs/port/phase2-decisions.md D8.
 *
 * Single-threaded replacement for every os- and __os-class symbol the PC link still
 * needs (port_sweep/link_surface.txt). Design contract:
 *
 *  - Message queues are REAL bounded FIFOs operating on the game's own
 *    OSMesgQueue structs (include/PR/os.h layout — never redefined here).
 *    Non-blocking send/recv return -1 on full/empty and recv leaves *msg
 *    untouched, which is what boss.c's `while (osRecvMesg(NOBLOCK) == 0)`
 *    drain and joy.c's inverted-polarity polls depend on.
 *  - OS_MESG_BLOCK does not block: it calls portPumpEvents() (weak no-op
 *    in port_weak_defaults.c; the fake scheduler provides the real pump) a bounded number of
 *    times, re-checking the queue after each, then gives up with -1.
 *  - The shim MANUFACTURES the completion messages hardware used to post:
 *    osPiStartDma, osContStartReadData/Query, osSetTimer. That keeps GE's
 *    retrace-driven boss.c main loop working essentially unmodified.
 *  - Threads are state-only (nothing ever runs them); VI/SP/DP/cache/TLB
 *    calls record state or do nothing.
 *
 * The pump is pcsched.c's. Also here: the EEPROM save file, osGetTime, and
 * the virtual controller bank the game reads its pads through.
 */
#include <string.h>
#include "port_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/stat.h> /* stat / mkdir: Data/Saves for eeprom.bin */
#ifdef _WIN32
#include <direct.h>   /* _mkdir */
#endif
/* No <stdarg.h> here: the repo's include/stdarg.h wrapper defines its guard
 * during glibc stdio.h's __need___va_list probe, so a later full include is
 * skipped and va_start never appears. osSyncPrintf uses __builtin_va_* -
 * exactly what gcc's stdarg.h macros expand to. */

#include <ultra64.h>
#include "port_video.h"
#include "port_sched.h"
#include "port_host.h"
#include "port_save.h"   /* portEepromState, portSaveFileThere */
#include "port_audio.h"
#include "port_console.h" /* portConIsOpen */
#include "libultra/io/controller.h" /* OSPifRam + the __osCont/__osSi internal API */
#include "port_libultra.h"
#include "joy.h"        /* JOY_SEATS: the virtual pad bank */
#include "game/file.h"  /* save_data / smallSave: EEPROM import from big-endian saves */

/* port_console.c: same output as the fprintf(stderr, ...) this replaced,
 * plus a silent copy in the tilde console ring (spec section 7). */
extern void portConLogf(const char *fmt, ...);

/* ==== data symbols the game links against ================================ */

u64 osClockRate = OS_CLOCK_RATE; /* 62.5 MHz bus clock, os.h macros divide by it */
u32 osTvType = OS_TV_NTSC;
u8 __osContLastCmd = CONT_CMD_RESET; /* "last PIF command" - anything != REQUEST_STATUS */
OSPifRam __osPfsPifRam;              /* PIF-ram mirror; stays zeroed on PC */

/* ==== event pump hook ==================================================== */

/* How many times a BLOCK recv/send re-pumps before giving up. One pump emits
 * (at most) one retrace on the scheduler side; 3 gives slack for chained
 * completions without risking an infinite stall. */
#define PORT_MQ_PUMP_TRIES 3

/* portPumpEvents' weak no-op, like every other default for a build without
 * video or netplay, is in port_weak_defaults.c. */

/* ==== time =============================================================== */

/*
 * Host monotonic microseconds scaled to the N64 counter rate (46.875 MHz =
 * OS_CPU_COUNTER). Same formula as PD's libultra.c:
 * count = us * (46875000/1000) / (1000000/1000) = us * 46875 / 1000.
 */
#ifdef _WIN32
/* Lean: only QueryPerformance* is used, and the full header pulls in
 * winsock.h, whose ntohl/ntohs prototypes are mangled by the macros of the
 * same name in bondconstants.h (via game/file.h above). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static u64 portHostMicroseconds(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (u64)((now.QuadPart * 1000000ull) / (u64)freq.QuadPart);
}

/* BSD string functions: glibc provides these, MinGW does not.
 * Signatures per include/PR/os.h:989 (int length). */
void bcopy(const void *src, void *dst, int len) { memmove(dst, src, (size_t)len); }
void bzero(void *dst, int len) { memset(dst, 0, (size_t)len); }
#else
static u64 portHostMicroseconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000000ull + (u64)ts.tv_nsec / 1000ull;
}
#endif

OSTime osGetTime(void)
{
    return (portHostMicroseconds() * 46875ull) / 1000ull;
}

u32 osGetCount(void)
{
    return (u32)osGetTime();
}

/* ==== threads (state-only; nothing runs them) ============================ */

void osCreateThread(OSThread *t, OSId id, void (*entry)(void *), void *arg, void *sp, OSPri pri)
{
    (void)entry; (void)arg; (void)sp;
    t->id = id;
    t->priority = pri;
    t->state = OS_STATE_STOPPED;
}

/* GE sometimes passes a THREAD ID where libultra takes a pointer
 * (init.c:274/277 pass RMON_THREAD_ID); on N64, small values reach
 * osSetThreadPri-family functions that treat NULL/current specially.
 * Guard against anything that isn't a plausible host pointer. */
#define PORT_THREAD_PTR_OK(t) ((uintptr_t)(t) >= 0x10000)

void osStartThread(OSThread *t)
{
    if (PORT_THREAD_PTR_OK(t)) t->state = OS_STATE_RUNNING;
}

void osStopThread(OSThread *t)
{
    if (PORT_THREAD_PTR_OK(t)) t->state = OS_STATE_STOPPED;
}

void osSetThreadPri(OSThread *t, OSPri pri)
{
    if (PORT_THREAD_PTR_OK(t)) t->priority = pri;
}

/* ==== message queues (real bounded FIFO, non-blocking core) ============== */

void osCreateMesgQueue(OSMesgQueue *mq, OSMesg *msgBuf, s32 count)
{
    /* no blocked threads and no pending messages; the rest is zero */
    *mq = (OSMesgQueue){ .msgCount = count, .msg = msgBuf };
}

s32 osSendMesg(OSMesgQueue *mq, OSMesg msg, s32 flag)
{
    if (mq->validCount >= mq->msgCount) {
        if (flag == OS_MESG_BLOCK) {
            s32 tries;
            for (tries = 0; tries < PORT_MQ_PUMP_TRIES && mq->validCount >= mq->msgCount; tries++) {
                portPumpEvents();
            }
        }
        if (mq->validCount >= mq->msgCount) {
            return -1;
        }
    }

    mq->msg[(mq->first + mq->validCount) % mq->msgCount] = msg;
    mq->validCount++;
    return 0;
}

/**
 * Jam = enqueue at the FRONT (next recv gets it first).
 */
s32 osJamMesg(OSMesgQueue *mq, OSMesg msg, s32 flag)
{
    if (mq->validCount >= mq->msgCount) {
        if (flag == OS_MESG_BLOCK) {
            s32 tries;
            for (tries = 0; tries < PORT_MQ_PUMP_TRIES && mq->validCount >= mq->msgCount; tries++) {
                portPumpEvents();
            }
        }
        if (mq->validCount >= mq->msgCount) {
            return -1;
        }
    }

    mq->first = (mq->first + mq->msgCount - 1) % mq->msgCount;
    mq->msg[mq->first] = msg;
    mq->validCount++;
    return 0;
}

/**
 * On empty: NOBLOCK returns -1 with *msg UNTOUCHED (joy.c's polls and
 * boss.c:448's drain loop rely on both halves of that). BLOCK pumps host
 * events up to PORT_MQ_PUMP_TRIES times before giving up — this is what
 * backs boss.c:458's blocking recv single-threaded.
 * msg may be NULL (ramrom.c romReceiveMesg, joy.c joyCheckStatus).
 */
s32 osRecvMesg(OSMesgQueue *mq, OSMesg *msg, s32 flag)
{
    if (mq->validCount <= 0) {
        if (flag == OS_MESG_BLOCK) {
            s32 tries;
            for (tries = 0; tries < PORT_MQ_PUMP_TRIES && mq->validCount <= 0; tries++) {
                portPumpEvents();
            }
        }
        if (mq->validCount <= 0) {
            return -1;
        }
    }

    if (msg != NULL) {
        *msg = mq->msg[mq->first];
    }
    mq->first = (mq->first + 1) % mq->msgCount;
    mq->validCount--;
    return 0;
}

/* ==== OS events ========================================================== */

/* _FINALROM is not defined in the PC build, so OS_NUM_EVENTS == 23. */
static struct {
    OSMesgQueue *mq;
    OSMesg msg;
} sEventTable[OS_NUM_EVENTS];

/**
 * Registrations kept code makes: OS_EVENT_SI (joy.c:133), OS_EVENT_SP/DP/
 * PRENMI (sched.c:178-180). The fake scheduler reads them back through
 * portOsGetEventMesg to post the interrupts hardware used to raise.
 */
void osSetEventMesg(OSEvent event, OSMesgQueue *mq, OSMesg msg)
{
    if (event < OS_NUM_EVENTS) {
        sEventTable[event].mq = mq;
        sEventTable[event].msg = msg;
    }
}

void portOsGetEventMesg(OSEvent event, OSMesgQueue **mq, OSMesg *msg)
{
    if (mq != NULL) {
        *mq = (event < OS_NUM_EVENTS) ? sEventTable[event].mq : NULL;
    }
    if (msg != NULL) {
        *msg = (event < OS_NUM_EVENTS) ? sEventTable[event].msg : NULL;
    }
}

/* ==== timer ============================================================== */

/**
 * The timer "fires" immediately: post msg to mq right now and return 0.
 * Sole kept caller is boss.c:187-188's controller settle loop
 * (osSetTimer(100ms) + BLOCK recv, four times) — with an immediate post the
 * loop just runs through; the 400ms of hardware settle time buys nothing on
 * PC. Repeating timers (interval != 0) would need the scheduler; no kept
 * caller uses one.
 */
s32 osSetTimer(OSTimer *timer, OSTime countdown, OSTime interval, OSMesgQueue *mq, OSMesg msg)
{
    timer->next = NULL;
    timer->prev = NULL;
    timer->interval = interval;
    timer->value = countdown;
    timer->mq = mq;
    timer->msg = msg;

    osSendMesg(mq, msg, OS_MESG_NOBLOCK);
    return 0;
}

/* ==== PI (cart bus) — "DMA" is memcpy, completion posted immediately ===== */

#if defined(PLATFORM_64BIT)
/*
 * 64-bit hosts (round 6, docs/port-ios/09-round6-shim.md). The PI device
 * address arrives as a u32, so it can only be a 32-bit GUEST address: the ROM
 * image is committed at guest 0x10000000 (pcsched.c portAllocRomImage), the
 * port's segment images at 0x1F000000 (segments.c), memp/high/dedicated above
 * that, all inside the window whose base has zero low 32 bits. CART_PTR()
 * rebuilds the live pointer. A value below 0x10000000 names nothing in this
 * port (0 = an unserved weak asset symbol; anything else is a truncated
 * pointer from outside the window, pointer-contract rule 4): say so and skip
 * the copy rather than memcpy from a wild address. The RAM side is a live
 * pointer from most callers but a bare guest address from the ones that route
 * it through an s32 (music.c's track buffers): GUEST_FIX repairs those and
 * passes full-width pointers through.
 */
#include "guestmem.h"

#define PORT_PI_MAX_WARN 16
static int s_PiWarnCount;

static void *portPiCartPtr(u32 devAddr, u32 nbytes, const char *what)
{
    if (devAddr < 0x10000000u) {
        if (s_PiWarnCount < PORT_PI_MAX_WARN) {
            s_PiWarnCount++;
            portConLogf("ge: %s: device address 0x%08X (size 0x%X) is not a guest cart/DRAM address - skipped%s\n",
                    what, devAddr, nbytes, s_PiWarnCount == PORT_PI_MAX_WARN ? " (further warnings muted)" : "");
        }
        return NULL;
    }
    return CART_PTR(devAddr);
}

static void portPiCopy(s32 direction, u32 devAddr, void *ram, u32 nbytes, const char *what)
{
    extern volatile unsigned int g_PortLoadProgress;   /* crash_handlers.c: a load is getting somewhere */
    void *dev;

    g_PortLoadProgress++;
    if (nbytes == 0) {
        return;
    }
    dev = portPiCartPtr(devAddr, nbytes, what);
    if (dev == NULL) {
        return;
    }
    ram = GUEST_FIX(ram);
    if (direction == OS_READ) {
        memcpy(ram, dev, nbytes);
    } else {
        memcpy(dev, ram, nbytes);
    }
}

s32 osPiStartDma(OSIoMesg *mb, s32 pri, s32 direction, u32 devAddr, void *vAddr, u32 nbytes, OSMesgQueue *mq)
{
    (void)pri;

    portPiCopy(direction, devAddr, vAddr, nbytes, "osPiStartDma");

    /* posted even for a skipped copy, so the caller's osRecvMesg never stalls */
    if (mb != NULL) {
        mb->hdr.retQueue = mq;
        mb->hdr.status = 0;
        mb->dramAddr = vAddr;
        mb->devAddr = devAddr;
        mb->size = nbytes;
    }

    osSendMesg(mq, (OSMesg)mb, OS_MESG_NOBLOCK);
    return 0;
}

s32 osPiRawStartDma(s32 direction, u32 devAddr, void *dramAddr, u32 size)
{
    portPiCopy(direction, devAddr, dramAddr, size, "osPiRawStartDma");
    return 0;
}
#else /* !PLATFORM_64BIT: Midas's 32-bit x86 arm, unchanged */
/**
 * "ROM addresses" on PC are host pointers (romdata is loaded/compiled in),
 * so DMA collapses to memcpy in the direction the caller asked for.
 * The real PI manager posts (OSMesg)mb to mq on completion; ramrom.c:44 and
 * audi.c:782 recv exactly one message per started DMA, so post it here.
 */
s32 osPiStartDma(OSIoMesg *mb, s32 pri, s32 direction, u32 devAddr, void *vAddr, u32 nbytes, OSMesgQueue *mq)
{
    extern volatile unsigned int g_PortLoadProgress;   /* crash_handlers.c: a load is getting somewhere */

    (void)pri;
    g_PortLoadProgress++;

    if (direction == OS_READ) {
        memcpy(vAddr, (const void *)devAddr, nbytes);
    } else {
        memcpy((void *)devAddr, vAddr, nbytes);
    }

    if (mb != NULL) {
        mb->hdr.retQueue = mq;
        mb->hdr.status = 0;
        mb->dramAddr = vAddr;
        mb->devAddr = devAddr;
        mb->size = nbytes;
    }

    osSendMesg(mq, (OSMesg)mb, OS_MESG_NOBLOCK);
    return 0;
}

/**
 * Raw variant: same memcpy, no completion message (the real one posts
 * nothing either — callers poll osPiGetStatus, which reports idle).
 */
s32 osPiRawStartDma(s32 direction, u32 devAddr, void *dramAddr, u32 size)
{
    if (direction == OS_READ) {
        memcpy(dramAddr, (const void *)devAddr, size);
    } else {
        memcpy((void *)devAddr, dramAddr, size);
    }
    return 0;
}
#endif /* PLATFORM_64BIT */

/**
 * IO reads hit PI-bus registers/carts that don't exist on PC. Report 0 data
 * (token.c:59 / usb.c:290 treat that as "nothing there").
 */
s32 osPiReadIo(u32 devAddr, u32 *data)
{
    (void)devAddr;
    if (data != NULL) {
        *data = 0;
    }
    return 0;
}

/** PI bus is never busy (init.c:133 busy-wait exits immediately). */
u32 osPiGetStatus(void)
{
    return 0;
}

/**
 * The real one spawns the PI manager thread AND initializes the command
 * queue it was handed (pi.c:8 passes &piCmdQ). Keep the queue init so the
 * struct is valid if anything ever touches it; skip the thread.
 */
void osCreatePiManager(OSPri pri, OSMesgQueue *cmdQ, OSMesg *cmdBuf, s32 cmdMsgCnt)
{
    (void)pri;
    osCreateMesgQueue(cmdQ, cmdBuf, cmdMsgCnt);
}

#if defined(PLATFORM_64BIT)
/*
 * 64-bit hosts: the u32 result is LOSSLESS for a pointer inside the guest
 * window (base with zero low 32 bits, pointer-contract rule 1) and for a value
 * that already is a bare guest address (< 4 GiB). A pointer to anything else
 * (exe .data/.bss, libc heap, a stack) loses its high word and no consumer can
 * rebuild it (rule 4). The signature is the decomp's, so the loss is made LOUD
 * instead: one warning per distinct caller, naming it. Each hit is a site that
 * must pass the live pointer (GBI words are uintptr_t) or move its buffer into
 * the window. Donor engine/port/src/libultra.c (its round-4 class).
 */
#include <dlfcn.h>

#define OSV2P_MAX_WARN 32
static void *s_Osv2pWarned[OSV2P_MAX_WARN];
static int s_Osv2pWarnCount;

static void osv2pReportLossy(void *va, void *ra)
{
    Dl_info info;
    int i;

    for (i = 0; i < s_Osv2pWarnCount; ++i) {
        if (s_Osv2pWarned[i] == ra) {
            return;
        }
    }
    if (s_Osv2pWarnCount >= OSV2P_MAX_WARN) {
        return;
    }
    s_Osv2pWarned[s_Osv2pWarnCount++] = ra;
    if (dladdr(ra, &info) && info.dli_sname != NULL) {
        portConLogf("ge: osVirtualToPhysical(%p) TRUNCATES a host pointer outside the guest window -> 0x%08x "
                "(unrecoverable). Caller: %s+0x%lx\n",
                va, (unsigned)(uintptr_t)va, info.dli_sname,
                (unsigned long)((char *)ra - (char *)info.dli_saddr));
    } else {
        portConLogf("ge: osVirtualToPhysical(%p) TRUNCATES a host pointer outside the guest window -> 0x%08x "
                "(unrecoverable). Caller ra=%p\n", va, (unsigned)(uintptr_t)va, ra);
    }
}

u32 osVirtualToPhysical(void *addr)
{
    if ((uintptr_t)addr >= GUEST_WINDOW_SIZE && !GUEST_IN_WINDOW(addr)) {
        osv2pReportLossy(addr, __builtin_return_address(0));
    }
    return (u32)(uintptr_t)addr;
}

/* The inverse (declared by os.h; no caller today): a guest address -> live. */
void *osPhysicalToVirtual(u32 pa)
{
    return GUEST_PTR(pa);
}
#else
/** No TLB, no KSEG0: virtual == physical (65 call sites, hottest os symbol). */
u32 osVirtualToPhysical(void *addr)
{
    return (u32)addr;
}
#endif

/* ==== VI ================================================================= */

/*
 * Dummy framebuffer sized for the largest mode GE selects (640x480 16-bit,
 * hi-res HAF1). Early derefs of osViGet*Framebuffer() before the game hands
 * over real buffers land here instead of faulting.
 */
static u64 sViDummyFramebuffer[(640 * 480 * 2) / sizeof(u64)];

static struct {
    OSMesgQueue *eventMq;  /* osViSetEvent registration (sched.c retrace queue) */
    OSMesg eventMsg;
    u32 retraceCount;
    OSViMode *mode;
    f32 xScale;
    f32 yScale;
    u32 specialFeatures;
    u8 black;
    u8 repeatLine;
    void *swapBuffer;      /* last osViSwapBuffer pointer */
} sViState = { NULL, NULL, 0, NULL, 1.0f, 1.0f, 0, 0, 0, NULL };

void osViSetMode(OSViMode *mode)
{
    sViState.mode = mode;
}

/**
 * sched.c registers its retrace queue+msg here; the fake scheduler retrieves
 * it via portOsViGetEvent to post OS_SC_RETRACE-driving messages per frame.
 */
void osViSetEvent(OSMesgQueue *mq, OSMesg msg, u32 retraceCount)
{
    sViState.eventMq = mq;
    sViState.eventMsg = msg;
    sViState.retraceCount = retraceCount;
}

void portOsViGetEvent(OSMesgQueue **mq, OSMesg *msg, u32 *retraceCount)
{
    if (mq != NULL) {
        *mq = sViState.eventMq;
    }
    if (msg != NULL) {
        *msg = sViState.eventMsg;
    }
    if (retraceCount != NULL) {
        *retraceCount = sViState.retraceCount;
    }
}

void osViSetXScale(f32 value)
{
    sViState.xScale = value;
}

void osViSetYScale(f32 value)
{
    sViState.yScale = value;
}

void osViSetSpecialFeatures(u32 func)
{
    sViState.specialFeatures = func;
}

void osViRepeatLine(u8 active)
{
    sViState.repeatLine = active;
}

void osViBlack(u8 active)
{
    sViState.black = active;
}

void osViSwapBuffer(void *frameBufPtr)
{
    sViState.swapBuffer = frameBufPtr;
}

/**
 * Without retrace latching, "current" and "next" are both simply the last
 * swapped buffer (dummy until the first swap).
 */
void *osViGetCurrentFramebuffer(void)
{
    return (sViState.swapBuffer != NULL) ? sViState.swapBuffer : (void *)sViDummyFramebuffer;
}

void *osViGetNextFramebuffer(void)
{
    return (sViState.swapBuffer != NULL) ? sViState.swapBuffer : (void *)sViDummyFramebuffer;
}

/** VI manager thread never exists; retrace comes from the fake scheduler. */
void osCreateViManager(OSPri pri)
{
    (void)pri;
}

/* osViModeTable[42] comes from the repo's own src/libultrare/io/vitbl.c,
 * compiled into the PC build (see CMakeLists) — real register data for the
 * fields kept code reads (fr.c/sched.c: comRegs.hStart/width/xScale,
 * fldRegs[].vStart/yScale/origin). */

/* ==== AI (audio DMA) — real backend lands with the audio track =========== */

/** 0 bytes buffered = "DMA drained"; audi.c then schedules a full frame. */
u32 osAiGetLength(void)
{
    return 0;
}

/** Any frequency is fine on PC; echo it back (audi.c:340 stores the result). */
s32 osAiSetFrequency(u32 frequency)
{
    return (s32)frequency;
}

s32 osAiSetNextBuffer(void *bufPtr, u32 nbytes)
{
    (void)bufPtr; (void)nbytes;
    return 0;
}

/* ==== controllers ======================================================== */

/**
 * Pad presence. Headless: controller 0 only. Video builds: slots come from
 * the SDL input backend (midas.ini pads=N forces the first N connected -
 * default all 4, so MP setup always offers 4 players; a pad with no
 * physical controller reads neutral, same as an idle plugged-in stick).
 * joy.c derives its connected-slots mask from errno & CONT_NO_RESPONSE_ERROR.
 * A connected pad reports a controller pak (CONT_CARD_ON) when the
 * per-player rumble toggle says so (midas.ini padN_rumble via
 * portInputPakPresent): joy.c's rumble state machine then runs osPfsInit
 * (shim: "wrong device" = a rumble pak, not a mempak) -> osMotorInit
 * (stub: ok) -> RUMBLEPAKINITSTATE_READY, so in-game rumble reaches
 * portInputRumble for exactly the players that want it. GE saves via
 * EEPROM, so no mempak code path cares.
 */
static u32 contConnectedMask(void)
{
    u32 mask;
#ifdef GE_VIDEO
    extern u32 portInputPadMask(void);
    mask = portInputPadMask();
#ifdef GE_IOS
    { /* round 9a: the iOS shell's published ports are plugged in too */
        extern unsigned int geHostPadMask(void);
        mask |= (u32)geHostPadMask();
    }
#endif
#else
    mask = 1;
    {   /* GE_MPDRIVEPADS=n (headless harness): pads 1..n-1 connected too, so an
         * offline GE_MP split-screen match with GE_MPDRIVE drives every player
         * (the headless build has no SDL pads; only pad 0 answered) */
        static s32 pads = -1;

        if (pads < 0)
        {
            const char *e = getenv("GE_MPDRIVEPADS");
            pads = (e != NULL) ? atoi(e) : 0;
        }
        if (pads > 1)
        {
            mask = (pads >= MAXCONTROLLERS) ? ((1u << MAXCONTROLLERS) - 1u) : ((1u << pads) - 1u);
        }
    }
#endif
    return mask;
}

void osContGetQuery(OSContStatus *data)
{
    u32 mask = contConnectedMask();
    s32 i;

    for (i = 0; i < MAXCONTROLLERS; i++) {
        data[i].type = 0;
        data[i].status = 0;
        if (mask & (1u << i)) {
            extern s32 portInputPakPresent(s32 slot);
            data[i].type = CONT_TYPE_NORMAL;
            data[i].status = portInputPakPresent(i) ? CONT_CARD_ON : 0;
            data[i].errno = 0;
        } else {
            data[i].errno = CONT_NO_RESPONSE_ERROR;
        }
    }
}

s32 osContInit(OSMesgQueue *mq, u8 *bitpattern, OSContStatus *data)
{
    if (bitpattern != NULL) {
        *bitpattern = (u8)contConnectedMask();
    }
    if (data != NULL) {
        osContGetQuery(data);
    }
    /* Prime the SI queue: on N64 the init transaction posts an SI event.
     * joyPoll's read path is a NOBLOCK recv that only samples when a
     * completion message is pending - without this first message the
     * read/start-read cycle never begins. */
    if (mq != NULL) {
        osSendMesg(mq, NULL, OS_MESG_NOBLOCK);
    }
    return 0;
}

/**
 * The SI would raise an interrupt when the read completes; post the
 * completion message NOW so joy.c's recv (BLOCK at joy.c:224, NOBLOCK poll
 * at joy.c:463) sees exactly one message per started read.
 */
s32 osContStartReadData(OSMesgQueue *mq)
{
    osSendMesg(mq, NULL, OS_MESG_NOBLOCK);
    return 0;
}

s32 osContStartQuery(OSMesgQueue *mq)
{
    osSendMesg(mq, NULL, OS_MESG_NOBLOCK);
    return 0;
}

#ifndef GE_VIDEO
/* Headless twin of input_pc.c's GE_MPDRIVE / GE_DRIVE (portInputPadMerge) -
 * keep the two in step. GE_MPDRIVE=1: every pad runs forward with per-pad
 * turn bursts, fire 3s of every 5s, an A tap and a B tap per 10s.
 * GE_DRIVE: slot 0 only (with no GE_MPDRIVE) - 1 = wander (forward + a
 * turn burst per 5s), 2 = pan in place, 3 = stand and fire 2s of every 3s,
 * 4 = stand, then back up (GE_DRIVEBACK="from,len" in polls, def 600,240),
 * 5 = weapon churn (A tap every 40 polls, fire between, slow turn),
 * 6 = aim sweep (R held, the stick walks the crosshair round a square, fire bursts).
 * Netplay then routes pad 0 to this machine's seat (net.c netInjectPads). */
static void shimHeadlessDrive(s32 idx, OSContPad *pad)
{
    static int mpdrive = -1;
    static int spdrive = 0;

    if (mpdrive < 0) {
        const char *e = getenv("GE_MPDRIVE");
        mpdrive = (e != NULL) && (e[0] != '0');
        e = getenv("GE_DRIVE");
        spdrive = (e != NULL) ? atoi(e) : 0;
    }
    if (spdrive && idx == 0 && !mpdrive) {
        static u32 sptick;
        u32 phase = sptick++ % 300u;
        if (spdrive == 2) {
            pad->stick_x = 55;
        } else if (spdrive == 3) {
            if (phase % 180u < 120u) {
                pad->button |= CONT_G;
            }
        } else if (spdrive == 5) {
            /* weapon churn: an A tap (next weapon) every 40 polls, fire
             * between, a slow turn (netplay hand-model reload repro) */
            if (phase % 40u < 3u) {
                pad->button |= CONT_A;
            } else if (phase % 40u >= 20u && phase % 40u < 30u) {
                pad->button |= CONT_G;
            }
            pad->stick_x = 20;
        } else if (spdrive == 6) {
            /* aim sweep (splitview gun-aim proof): hold R (aim), the stick
             * walks the crosshair round a square, fire bursts */
            const u32 q = (phase / 75u) & 3u;
            pad->button |= CONT_R;
            pad->stick_x = (q == 0u) ? 60 : (q == 2u) ? -60 : 0;
            pad->stick_y = (q == 1u) ? 60 : (q == 3u) ? -60 : 0;
            if (phase % 60u < 20u) {
                pad->button |= CONT_G;
            }
        } else if (spdrive == 4) {
            static s32 from = -1, len;
            if (from < 0) {
                const char *b = getenv("GE_DRIVEBACK");
                from = 600; len = 240;
                if (b != NULL) sscanf(b, "%d,%d", &from, &len);
            }
            if (sptick > (u32) from && sptick <= (u32) (from + len)) {
                pad->stick_y = -70;
            }
        } else {
            pad->stick_y = 70;
            pad->stick_x = (phase < 40u) ? 35 : 0;
        }
    }
    if (mpdrive && idx < MAXCONTROLLERS) {
        static u32 tick[MAXCONTROLLERS];
        static s8 turndir[MAXCONTROLLERS];
        static u32 rng = 0x12345675u;
        u32 t = tick[idx]++ + (u32) idx * 137u;
        u32 phase = t % 300u;
        u32 phase10 = t % 600u;
        if (phase == 0u || turndir[idx] == 0) {
            rng = rng * 1664525u + 1013904223u;
            turndir[idx] = ((rng >> 16) & 1u) ? 45 : -45;
        }
        pad->stick_y = 70;
        pad->stick_x = (phase < 70u) ? turndir[idx] : 0;
        if (phase < 180u) {
            pad->button |= CONT_G;
        }
        if (phase10 < 3u) {
            pad->button |= CONT_A;
        } else if (phase10 >= 300u && phase10 < 303u) {
            pad->button |= CONT_B;
        }
        {   /* GE_MPDRIVELEAN=1: a lean (R held + a C side, the aim-mode lean) for
             * half a second of every 5 s, alternating sides - the lean-count proof */
            static int lean = -1;
            if (lean < 0) {
                const char *e = getenv("GE_MPDRIVELEAN");
                lean = (e != NULL) && (e[0] == '1');
            }
            if (lean && phase >= 200u && phase < 230u) {
                pad->button |= CONT_R | ((phase10 < 300u) ? L_CBUTTONS : R_CBUTTONS);
            }
        }
    }
}
#endif

/**
 * errno mirrors osContGetQuery. With video built, pad 0 = keyboard per
 * midas.ini bindings (videoGetPad) merged with SDL controller 0; pads 1-3 =
 * SDL controllers (input_pc.c), plus a keyboard of their own when one is
 * assigned (videoGetPad for that slot). Headless builds keep neutral pads
 * (bar the GE_MPDRIVE / GE_DRIVE harness drive, shimHeadlessDrive).
 */
void osContGetReadData(OSContPad *data)
{
    u32 mask = contConnectedMask();
    s32 i;

    { /* bring-up (GE_DUMP_BOND): is the joy poll pump alive at all? */
        static u32 calls;
        calls++;
        if (calls == 1 || (calls % 300) == 0) {
            f32 v[1];
            v[0] = (f32)calls;
            ge_dbg_vec("contread calls", v, 1);
        }
    }

    for (i = 0; i < MAXCONTROLLERS; i++) {
        data[i].button = 0;
        data[i].stick_x = 0;
        data[i].stick_y = 0;
        data[i].errno = (mask & (1u << i)) ? 0 : CONT_NO_RESPONSE_ERROR;
    }
    for (i = MAXCONTROLLERS; i < JOY_SEATS; i++) {
        /* the virtual pads of online seats 4-7 (joy.h): neutral unless
         * netInjectPads fills them below - never a 20-poll-old ring entry */
        data[i].button = 0;
        data[i].stick_x = 0;
        data[i].stick_y = 0;
        data[i].errno = 0;
    }

#ifdef GE_VIDEO
    {
        extern s32 portInputSlotHasKeyboard(s32 slot);   /* input_pc.c: a split-screen player's own keyboard */
        extern void portInputPadMerge(s32 idx, OSContPad *pad);
        extern void portInputPadGadgetChord(s32 idx, OSContPad *pad);
        extern void portInputPadNeutral(s32 idx);
        extern void portInputPollTick(void);
        static int noinput = -1;

        portEnvSet("GE_NOINPUT", &noinput);

        videoGetPad(0, &data[0]); /* keyboard + capture-run harness knobs */
        for (i = 1; i < MAXCONTROLLERS; i++) {
            /* MULTIPLE KEYBOARDS: a player above 1 with a keyboard of its own
             * (never under GE_NOINPUT: stray keys stay out of a harness run) */
            if (!noinput && portInputSlotHasKeyboard(i)) {
                videoGetPad(i, &data[i]);
            }
        }
        portInputPollTick();   /* slot housekeeping, BEFORE any merge reads a pad handle */

        /* GE_MPDRIVE must run even under GE_NOINPUT (the soak recipe sets
         * both) - noinput exists to block STRAY real input, but skipping
         * the merge also skipped the synthetic drive: every "drive" soak
         * to date ran with four stationary players and traversal was
         * never exercised. */
        {
            static int mpdrive = -1;
            if (mpdrive < 0) {
                const char *e = getenv("GE_MPDRIVE");
                mpdrive = (e != NULL) && (e[0] != '0');
                /* same rule for the other synthetic drives that live in
                 * the merge: GE_SKIPINTRO's A-tap never fired under
                 * GE_NOINPUT, so a "no stray input" run sat in the intro
                 * swirl forever. */
                e = getenv("GE_SKIPINTRO");
                if ((e != NULL) && (e[0] != '0')) mpdrive = 1;
                e = getenv("GE_DRIVE");
                if ((e != NULL) && (e[0] != '0')) mpdrive = 1;
            }
            if (portConIsOpen()) {
                /* Console open: every pad reads neutral, not just the keyboard,
                 * because a controller reaches joy_port through
                 * portInputPadMerge and a held stick would steer Bond while
                 * typing. The commit below still runs with all-zero downs so
                 * held Port actions release cleanly. */
                for (i = 0; i < MAXCONTROLLERS; i++) {
                    data[i].button = 0;
                    data[i].stick_x = 0;
                    data[i].stick_y = 0;
                    portInputPadNeutral(i); /* the twin-stick / digital-move caches the game reads beside data[] */
                }
            } else if (!noinput || mpdrive) {
                for (i = 0; i < MAXCONTROLLERS; i++) {
                    portInputPadMerge(i, &data[i]);
                    portInputPadGadgetChord(i, &data[i]); /* padN_gadget_switch: B then Z = next gadget */
                }
            }
        }

#ifdef GE_IOS
        if (!portConIsOpen() && !noinput) { /* round 9a: the iOS shell's touch/pad seam
                                 * (port/apple/hostinput.c), merged like one more
                                 * source: before the Port commit and the gate.
                                 * Round 9c: GE_NOINPUT blocks it like any real input */
            extern void geHostInputPoll(void *pads);
            geHostInputPoll(data);
        }
#endif
        /* the Port suite's commit (joy_port.c portJoyPortPollCommit) is below,
         * after the netplay injection: see there */

        { /* N64 octagonal stick gate: 85 cardinals, 65/axis diagonals -
           * every source (keyboard, controller, harness) funnels through
           * here, so nothing can exceed the real stick's envelope. */
            extern void portInputStickGate(OSContPad *pad, s32 slot);
            for (i = 0; i < MAXCONTROLLERS; i++) {
                portInputStickGate(&data[i], i);
            }
        }
        { /* GE_INPUTREC / GE_INPUTPLAY (inputrec.c): pad 0 as the game reads it */
            extern void portInputRecPad(OSContPad *pad);
            portInputRecPad(&data[0]);
        }
    }
#else
    /* HEADLESS: input_pc.c (where GE_MPDRIVE / GE_DRIVE live, in
     * portInputPadMerge) is not in this build, so a headless soak's drive
     * did nothing and every player stood still - deathmatch and Co-Op
     * alike. The same synthetic drive, here. */
    for (i = 0; i < MAXCONTROLLERS; i++) {
        shimHeadlessDrive(i, &data[i]);
    }
#ifdef PORT
    { /* no live source either, but GE_INPUTREC / GE_INPUTPLAY (inputrec.c) still
       * record / replay pad 0 - the determinism gate's scripted input
       * (scripts/port/determinism_gate.sh) */
        extern void portInputRecPad(OSContPad *pad);
        portInputRecPad(&data[0]);
    }
#endif
#endif
    { /* GE_PADSTICK="pad,x,y,from,until" (harness): pad <pad> (0 = player 1) holds the stick at x, y
       * from poll <from> to <until> - one player walks while the others stand (both builds; GE_AUTOSTICK
       * is the keyboard's alone and never reaches a windowed MP player under GE_NOINPUT) */
        static int ps_pad = -2, ps_x, ps_y, ps_from, ps_until;
        static u32 ps_polls;
        if (ps_pad == -2) {
            const char *e = getenv("GE_PADSTICK");
            ps_pad = -1;
            if (e == NULL || sscanf(e, "%d,%d,%d,%d,%d", &ps_pad, &ps_x, &ps_y, &ps_from, &ps_until) != 5) {
                ps_pad = -1;
            }
        }
        ps_polls++;
        if (ps_pad >= 0 && ps_pad < MAXCONTROLLERS && ps_polls >= (u32) ps_from && ps_polls <= (u32) ps_until) {
            data[ps_pad].stick_x = (s8) ps_x;
            data[ps_pad].stick_y = (s8) ps_y;
        }
    }

    { /* GE_PADBTN="pad,mask,from,until[;pad,mask,from,until...]" (harness, never midas.ini): pad
       * <pad> holds N64 buttons <mask> (0x2000 Z, 0x8000 A, 0x4000 B; hex or decimal) from poll
       * <from> to <until> - scripted presses for a headless proof (docs/port/mine-auto-switch.md) */
        static int pb_n = -1, pb_pad[8], pb_mask[8], pb_from[8], pb_until[8];
        static u32 pb_polls;
        int k;
        if (pb_n < 0) {
            const char *e = getenv("GE_PADBTN");
            pb_n = 0;
            while (e != NULL && *e != '\0' && pb_n < 8) {
                char mask[16];
                if (sscanf(e, "%d,%15[^,],%d,%d", &pb_pad[pb_n], mask, &pb_from[pb_n], &pb_until[pb_n]) != 4) {
                    break;
                }
                pb_mask[pb_n++] = (int) strtol(mask, NULL, 0);
                e = strchr(e, ';');
                e = (e != NULL) ? e + 1 : NULL;
            }
        }
        pb_polls++;
        for (k = 0; k < pb_n; k++) {
            if (pb_pad[k] >= 0 && pb_pad[k] < MAXCONTROLLERS && pb_polls >= (u32) pb_from[k] && pb_polls <= (u32) pb_until[k]) {
                data[pb_pad[k]].button |= (u16) pb_mask[k];
            }
        }
    }

    { /* Port suite (joy_port.c): every source has ORed its "down" bits
       * (keyboard -> pad 0 in videoGetPad, controller custom maps -> their
       * slot in portInputPadMerge, a remote seat's cmd -> its slot in
       * netInjectPads) - commit = edge/latch per pad, once per poll,
       * GE_NOINPUT included (GE_JOYPORT_AUTO must still fire). On EVERY
       * build and after the injection: a headless build never committed, so
       * a dedicated host dropped each remote seat's use / reload / walk /
       * crouch / inventory binds; a rendering host committed them a poll
       * after the cmd's sticks and buttons. */
        extern void portJoyPortPollCommit(void);
#ifndef GE_VIDEO
        static int oldnocommit = -1;   /* GE_HLNOCOMMIT=1: the old headless (no commit), for an A/B */
        portEnvSet("GE_HLNOCOMMIT", &oldnocommit);
        if (!oldnocommit)
#endif
        portJoyPortPollCommit();
    }
}

/* ==== SI / controller-pak internals (referenced by src/motor.c) ========== */

/** SI access arbitration between threads — meaningless single-threaded. */
void __osSiGetAccess(void)
{
}

void __osSiRelAccess(void)
{
}

/** PIF-ram DMA: nothing to transfer; __osPfsPifRam stays zeroed. */
s32 __osSiRawStartDma(s32 direction, void *dramAddr)
{
    (void)direction; (void)dramAddr;
    return 0;
}

/** No controller pak on PC: every pak-ram access reports "no pack". */
s32 __osContRamRead(OSMesgQueue *mq, int channel, u16 address, u8 *buffer)
{
    (void)mq; (void)channel; (void)address; (void)buffer;
    return PFS_ERR_NOPACK;
}

s32 __osContRamWrite(OSMesgQueue *mq, int channel, u16 address, u8 *buffer, int force)
{
    (void)mq; (void)channel; (void)address; (void)buffer; (void)force;
    return PFS_ERR_NOPACK;
}

u8 __osContAddressCrc(u16 addr)
{
    (void)addr;
    return 0;
}

/* ==== EEPROM (GE cart is 4 kbit: 64 x 8-byte blocks = 512 bytes) ========= */

#define PORT_EEPROM_BLOCKS EEPROM_MAXBLOCKS /* 64 — the 4k part, NOT PD's 16k */
#define PORT_EEPROM_SIZE (PORT_EEPROM_BLOCKS * EEPROM_BLOCK_SIZE)

/* Persisted to Data/Saves/eeprom.bin: loaded lazily on first access and
 * rewritten whole (512 bytes) after every write. A missing or short file
 * behaves as a blank cart (the save checksum fails and defaults are
 * re-initialized); an old ./eeprom.bin is moved into Data/Saves on the first
 * load that finds none there. */
#define PORT_EEPROM_DIR  "Data/Saves"
#define PORT_EEPROM_FILE PORT_EEPROM_DIR "/eeprom.bin"
#define PORT_EEPROM_OLD  "eeprom.bin"   /* where older builds kept it (next to the exe) */

static u8 sEeprom[PORT_EEPROM_SIZE];

void fileGenerateCRC(u8 *addressA, u8 *addressB, save_data *retval); /* game/crc.c */

/* One header or folder record: keep it if its checksums pass as stored by the
 * port (host order), else convert it if they pass as big-endian cart data. */
static s32 eepromImportRecord(u8 *rec, u32 len, s32 optionsoff)
{
    save_data crc;
    s32 host[2];

    memcpy(host, rec, sizeof(host));
    fileGenerateCRC(rec + 8, rec + len, &crc);
    if (crc.chksum1 == host[0] && crc.chksum2 == host[1]) {
        return 0;
    }
    if (crc.chksum1 != (s32) portBe32(rec) || crc.chksum2 != (s32) portBe32(rec + 4)) {
        return 0;
    }
    if (optionsoff >= 0) {
        u16 options = (u16)((rec[optionsoff] << 8) | rec[optionsoff + 1]);

        memcpy(rec + optionsoff, &options, sizeof(options));
        fileGenerateCRC(rec + 8, rec + len, &crc);
    }
    memcpy(rec, &crc.chksum1, sizeof(s32));
    memcpy(rec + 4, &crc.chksum2, sizeof(s32));
    return 1;
}

/* Project64 .eep files and real carts hold GE's save structs big-endian; the
 * port stores them in host order. Convert records that only validate big-endian. */
static void eepromImportN64(void)
{
    s32 converted = 0;
    s32 i;

    converted += eepromImportRecord(sEeprom, sizeof(smallSave), -1);
    for (i = 0; i < 5; i++) {
        converted += eepromImportRecord(sEeprom + sizeof(smallSave) + i * sizeof(save_data),
                sizeof(save_data), offsetof(save_data, options));
    }
    if (converted) {
        portConLogf("ge: eeprom: imported %d big-endian (Project64/cart) records\n", converted);
    }
}

static void eepromEnsureDir(void)
{
    static const char *const dirs[] = { "Data", PORT_EEPROM_DIR };
    int i;

    for (i = 0; i < 2; i++) {
        char path[1024];
        struct stat st;

        snprintf(path, sizeof(path), "%s", portRootPath(dirs[i]));
        if (stat(path, &st) != 0) {
#ifdef _WIN32
            _mkdir(path);
#else
            mkdir(path, 0755);
#endif
        }
    }
}


static const char *eepromName(void)
{
    return PORT_EEPROM_FILE;
}

/* ...and where older builds kept it, next to the exe */
static const char *eepromOldName(void)
{
    return PORT_EEPROM_OLD;
}

static int sEepromLoaded;
#ifdef PORT
static s32 sEepromState;
static void eepromLoad(void);

s32 portEepromState(void)
{
    eepromLoad();
    return sEepromState;
}
#endif

/* SOFT RESET (softreset.c): read the save again on the next access - after a
 * switch it is a different cart's file (eeprom-<mod>.bin), and either way a
 * power-on starts from what is on disk (every write already went there) */
void portEepromSoftReset(void)
{
#ifdef PORT
    sEepromState = 0;
#endif
    sEepromLoaded = 0;
    memset(sEeprom, 0, sizeof(sEeprom));
}

static void eepromLoad(void)
{
    FILE *f;

    if (sEepromLoaded) {
        return;
    }
    sEepromLoaded = 1;
    f = portRootFopen(eepromName(), "rb");
#ifdef PORT
    if (f == NULL && portSaveFileThere(portRootPath(eepromName()))) {
        /* there but locked or unreadable: not a blank cart, and an older file must not be
         * moved over it (port_save.c keeps the import owed) */
        sEepromState = -1;
        portConLogf("ge: eeprom: %s is there but cannot be opened\n", portRootPath(eepromName()));
        return;
    }
#endif
    if (f == NULL && (f = portRootFopen(eepromOldName(), "rb")) != NULL) {
        /* the pre-Data/Saves file: move it, so the next save lands beside it */
        char from[1024];
        char to[1024];

        fclose(f);
        eepromEnsureDir();
        snprintf(from, sizeof(from), "%s", portRootPath(eepromOldName()));
        snprintf(to, sizeof(to), "%s", portRootPath(eepromName()));
        if (rename(from, to) == 0) {
            portConLogf("ge: eeprom: moved %s to %s\n", from, to);
            f = portRootFopen(eepromName(), "rb");
        } else {
            portConLogf("ge: eeprom: could not move %s into %s - reading it there\n", from, PORT_EEPROM_DIR);
            f = portRootFopen(eepromOldName(), "rb");   /* the first save then writes the new place */
        }
    }
#ifdef PORT
    if (f == NULL && (portSaveFileThere(portRootPath(eepromName())) || portSaveFileThere(portRootPath(eepromOldName())))) {
        sEepromState = -1;
    }
#endif
    if (f != NULL) {
        size_t n = fread(sEeprom, 1, sizeof(sEeprom), f);
        fclose(f);
        portConLogf("ge: %s loaded (%u bytes)\n", eepromName(), (unsigned)n);
#ifdef PORT
        sEepromState = (n == sizeof(sEeprom)) ? 1 : -1;
#endif
        if (n == sizeof(sEeprom)) {
            eepromImportN64();
        }
    }
}

static void eepromFlush(void)
{
    FILE *f;

    if (getenv("GE_NOSAVEWRITE") != NULL) {
        return;   /* a Fair Host server shares the player's folder: never its save (netfair.c) */
    }
    eepromEnsureDir();
    f = portRootFopen(eepromName(), "wb");
    if (f == NULL) {
        static int warned;
        if (!warned) {
            warned = 1;
            portConLogf("ge: cannot write %s - saves are memory-only\n",
                    portRootPath(eepromName()));
        }
        return;
    }
    fwrite(sEeprom, 1, sizeof(sEeprom), f);
    fclose(f);
}

s32 osEepromProbe(OSMesgQueue *mq)
{
    (void)mq;
    eepromLoad();
    return EEPROM_TYPE_4K;
}

s32 osEepromRead(OSMesgQueue *mq, u8 address, u8 *buffer)
{
    (void)mq;
    if (address >= PORT_EEPROM_BLOCKS) {
        return -1;
    }
    eepromLoad();
    memcpy(buffer, sEeprom + (u32)address * EEPROM_BLOCK_SIZE, EEPROM_BLOCK_SIZE);
    return 0;
}

s32 osEepromWrite(OSMesgQueue *mq, u8 address, u8 *buffer)
{
    (void)mq;
    if (address >= PORT_EEPROM_BLOCKS) {
        return -1;
    }
    eepromLoad();
    memcpy(sEeprom + (u32)address * EEPROM_BLOCK_SIZE, buffer, EEPROM_BLOCK_SIZE);
    eepromFlush();
    return 0;
}

s32 osEepromLongRead(OSMesgQueue *mq, u8 address, u8 *buffer, int nbytes)
{
    (void)mq;
    if ((u32)address * EEPROM_BLOCK_SIZE + (u32)nbytes > PORT_EEPROM_SIZE) {
        return -1;
    }
    eepromLoad();
    memcpy(buffer, sEeprom + (u32)address * EEPROM_BLOCK_SIZE, nbytes);
    return 0;
}

s32 osEepromLongWrite(OSMesgQueue *mq, u8 address, u8 *buffer, int nbytes)
{
    (void)mq;
    if ((u32)address * EEPROM_BLOCK_SIZE + (u32)nbytes > PORT_EEPROM_SIZE) {
        return -1;
    }
    eepromLoad();
    memcpy(sEeprom + (u32)address * EEPROM_BLOCK_SIZE, buffer, nbytes);
    eepromFlush();
    return 0;
}

/* ==== controller pak (PFS) =============================================== */

/**
 * No pak. joy.c:186 treats anything except PFS_ERR_ID_FATAL/PFS_ERR_DEVICE
 * as "not a rumble pak" and leaves the slot alone. (Rumble arrives later via
 * PD-style osMotorProbe against the input backend.)
 */
s32 osPfsInit(OSMesgQueue *mq, OSPfs *pfs, int channel)
{
    /* "wrong device type": the inserted pak is a RUMBLE pak, not a
     * mempak - exactly the answer joy.c's rumble state machine needs to
     * proceed to osMotorInit (NOPACK made it skip, which is why in-game
     * rumble never armed while the launcher's direct test buzzed). */
    (void)mq; (void)pfs; (void)channel;
    return PFS_ERR_DEVICE;
}

/* ==== SP / DP (RSP+RDP belong to the fake scheduler / renderer) ========== */

void osSpTaskLoad(OSTask *task)
{
    (void)task;
}

void osSpTaskStartGo(OSTask *task)
{
    (void)task;
}

void osSpTaskYield(void)
{
}

/** 0 = "task did not yield" — sched.c:348 then treats the task as done. */
OSYieldResult osSpTaskYielded(OSTask *task)
{
    (void)task;
    return 0;
}

void osDpSetStatus(u32 data)
{
    (void)data;
}

/** Perf counters (clock/cmd/pipe/tmem); sched.c passes u32[4]. All idle. */
void osDpGetCounters(u32 *counters)
{
    counters[0] = 0;
    counters[1] = 0;
    counters[2] = 0;
    counters[3] = 0;
}

s32 osDpSetNextBuffer(void *bufPtr, u64 nbytes)
{
    (void)bufPtr; (void)nbytes;
    return 0;
}

/* ==== CPU housekeeping: cache / TLB / FPU / interrupts =================== */

void osInvalDCache(void *vaddr, s32 nbytes)
{
    (void)vaddr; (void)nbytes;
}

void osInvalICache(void *vaddr, s32 nbytes)
{
    (void)vaddr; (void)nbytes;
}

void osWritebackDCache(void *vaddr, s32 nbytes)
{
    (void)vaddr; (void)nbytes;
}

void osWritebackDCacheAll(void)
{
}

void osUnmapTLB(s32 index)
{
    (void)index;
}

/** init.c:162 reads, ors FS|EV, writes back — flush-to-zero is host default. */
u32 __osGetFpcCsr(void)
{
    return 0;
}

u32 __osSetFpcCsr(u32 value)
{
    (void)value;
    return 0;
}

/**
 * The SDK masks interrupts around its event queues and player lists because the
 * audio thread shares them with the game; on PC that is the AL lock in
 * audio_pc.c (portAudioIntMask), one SDL mutex the audio thread also holds
 * around alAudioFrame. OS_IM_NONE takes it, any other value releases it; the
 * return value is only a cookie to pass back (see the nesting note there).
 */
OSIntMask osSetIntMask(OSIntMask mask)
{

    return portAudioIntMask(mask);
}

void osInitialize(void)
{
}

/* ==== host IO (Indy dev-station link — no host on PC) ==================== */

void osReadHost(void *dramAddr, u32 nbytes)
{
    (void)dramAddr; (void)nbytes;
}

void osWriteHost(void *dramAddr, u32 nbytes)
{
    (void)dramAddr; (void)nbytes;
}

/* ==== debug printf ======================================================= */

void osSyncPrintf(const char *fmt, ...)
{
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    vfprintf(stdout, fmt, args);
    __builtin_va_end(args);
}
