#include <ultra64.h>
#ifdef PORT
#include "guestmem.h"
#endif
#include <ramrom.h>
#include <memp.h>
#include "image_bank.h"
#ifdef PORT
#include <gimgfixup.h>
#endif
#include "port_game.h"
#include "image.h"

#include <stdlib.h> /* texReset pristine-bank snapshot */
#include <string.h>

// bss
//8008D0A0
u8* img_curpos;
//8008D0A4
u32 img_curdatatable;
//8008D0A8
s32 img_bitcount;
//8008D0AC
s32 dword_CODE_bss_8008D0AC;
//8008D0B0;
s32 globalbank_rdram_offset;
//8008D0B4;
s32 *pGlobalimagetable;
//8008D0B8;
struct sImageTableEntry *genericimage;
//8008D0BC
struct sImageTableEntry *impactimages;
//8008D0C0
struct sImageTableEntry *explosion_smokeimages;
//8008D0C4
struct sImageTableEntry *scattered_explosions;
//8008D0C8
struct sImageTableEntry *flareimage1;
//8008D0CC
struct sImageTableEntry *flareimage2;
//8008D0D0
struct sImageTableEntry *flareimage3;
//8008D0D4
struct sImageTableEntry *flareimage4;
//8008D0D8
struct sImageTableEntry *flareimage5;
//8008D0DC
struct sImageTableEntry *ammo9mmimage;
//8008D0E0
struct sImageTableEntry *rifleammoimage;
//8008D0E4
struct sImageTableEntry *shotgunammoimage;
//8008D0E8
struct sImageTableEntry *knifeammoimage;
//8008D0EC
struct sImageTableEntry *glaunchammoimage;
//8008D0F0
struct sImageTableEntry *rocketammoimage;
//8008D0F4
struct sImageTableEntry *genericmineammoimage;
//8008D0F8
struct sImageTableEntry *grenadeammoimage;
//8008D0FC
struct sImageTableEntry *magnumammoimage;
//8008D100
struct sImageTableEntry *goldengunammoimage;
//8008D104
struct sImageTableEntry *remotemineammoimage;
//8008D108
struct sImageTableEntry *timedmineammoimage;
//8008D10C
struct sImageTableEntry *proxmineammoimage;
//8008D110
struct sImageTableEntry *tankammoimage;
//8008D114;
struct sImageTableEntry *crosshairimage;
//8008D118
struct sImageTableEntry *betacrosshairimage;
//8008D11C
struct sImageTableEntry *glassoverlayimage;
//8008D120
struct sImageTableEntry *monitorimages;
//8008D124
struct sImageTableEntry *skywaterimages;
//8008D128
struct sImageTableEntry *mainfolderimages;
//8008D12C
struct sImageTableEntry *mpradarimages;
//8008D130
struct sImageTableEntry *mpcharselimages;
//8008D134
struct sImageTableEntry *mpstageselimages;


extern u8* _GlobalimagetableSegmentRomStart;


void texSetBitstring(u8 *pos) {
    img_curpos = pos;
    img_curdatatable = 0;
    img_bitcount = 0;
}



u32 texReadBits(s32 bitCount)
{
    if (img_bitcount < bitCount)
    {
        do
        {
            img_curdatatable = (*img_curpos | (img_curdatatable << 8));
            img_curpos++;
            img_bitcount = img_bitcount + 8;
        } while (img_bitcount < bitCount);
    }
    
    img_bitcount -= bitCount;
    return (img_curdatatable >> img_bitcount) & ((1 << bitCount) - 1);
}



extern u32* _GlobalimagetableSegmentStart;
extern u32* _GlobalimagetableSegmentEnd;
extern void* s_genericimage;
extern void* s_impactimages;
extern void* s_explosion_smokeimages;
extern void* s_scattered_explosions;
extern void* s_flareimage1;
extern void* s_flareimage2;
extern void* s_flareimage3;
extern void* s_flareimage4;
extern void* s_flareimage5;
extern void* s_ammo9mmimage;
extern void* s_rifleammoimage;
extern void* s_shotgunammoimage;
extern void* s_knifeammoimage;
extern void* s_glammoimage;
extern void* s_rocketammoimage;
extern void* s_genericmineammoimage;
extern void* s_grenadeammoimage;
extern void* s_magnumammoimage;
extern void* s_goldengunammoimage;
extern void* s_remotemineammoimage;
extern void* s_timedmineammoimage;
extern void* s_proxmineammoimage;
extern void* s_tankammoimage;
extern void* s_crosshairimage;
extern void* s_betacrosshairimage;
extern void* s_glassoverlayimage;
extern void* s_monitorimages;
extern void* s_skywaterimages;
extern void* s_mainfolderimages;
extern void* s_mpradarimages;
extern void* s_mpcharselimages;
extern void* s_mpstageselimages;

extern Gfx* globalDL_0x000;
extern Gfx* globalDL_0x078;
extern Gfx* globalDL_0x120;
extern Gfx* globalDL_0x1c8;
extern Gfx* globalDL_0x270;
extern Gfx* globalDL_0x318;
extern Gfx* globalDL_0x3c0;
extern Gfx* globalDL_0x468;
extern Gfx* globalDL_0x510;
extern Gfx* globalDL_0x5b8;
extern Gfx* globalDL_0x660;
extern Gfx* globalDL_0x708;
extern Gfx* globalDL_0x7b0;
extern Gfx* globalDL_0x858;
extern Gfx* globalDL_0x900;
extern Gfx* globalDL_0x9a8;
extern Gfx* globalDL_0xa50;

#ifdef PORT
#if defined(__x86_64__) || defined(__aarch64__)
/* D39 (docs/dev/findings.md): on N64 all 49 symbols above link inside the
 * Globalimagetable segment at physical 0x02xxxxxx (ge007.ld), so
 * `globalbank_rdram_offset + (u32)&sym` rebases each onto pGlobalimagetable.
 * A PE image cannot sit at 0x02xxxxxx, so (u32)&sym is the low 32 bits of an
 * exe address — garbage. Use each symbol's offset within the segment instead
 * (verified by byte-tiling all 49 arrays against ROM [0x1029D160, 0x1029E558),
 * NTSC; offsets are region-independent). pGlobalimagetable is s32-safe (V1
 * @ 0x70xxxxxx, see port/src/dram.c), so the same u32 math yields the correct
 * 64-bit pointer. NOTE: this also requires _GlobalimagetableSegmentEnd to span
 * the full linked .data (Gfx DLs + sImageTableEntry tables = 0x13F8), not just
 * the 0xAC8-byte CSV asset — see port/src/romassets_u.s. */
enum {
    g_pc_gimg_off_s_genericimage = 0xAC8,
    g_pc_gimg_off_s_impactimages = 0xAD4,
    g_pc_gimg_off_s_explosion_smokeimages = 0xBC4,
    g_pc_gimg_off_s_scattered_explosions = 0xC0C,
    g_pc_gimg_off_s_flareimage1 = 0xC48,
    g_pc_gimg_off_s_flareimage2 = 0xC54,
    g_pc_gimg_off_s_flareimage3 = 0xC60,
    g_pc_gimg_off_s_flareimage4 = 0xC6C,
    g_pc_gimg_off_s_flareimage5 = 0xC78,
    g_pc_gimg_off_s_ammo9mmimage = 0xC84,
    g_pc_gimg_off_s_rifleammoimage = 0xC90,
    g_pc_gimg_off_s_shotgunammoimage = 0xC9C,
    g_pc_gimg_off_s_knifeammoimage = 0xCA8,
    g_pc_gimg_off_s_glammoimage = 0xCB4,
    g_pc_gimg_off_s_rocketammoimage = 0xCC0,
    g_pc_gimg_off_s_genericmineammoimage = 0xCCC,
    g_pc_gimg_off_s_grenadeammoimage = 0xCD8,
    g_pc_gimg_off_s_magnumammoimage = 0xCE4,
    g_pc_gimg_off_s_goldengunammoimage = 0xCF0,
    g_pc_gimg_off_s_remotemineammoimage = 0xCFC,
    g_pc_gimg_off_s_timedmineammoimage = 0xD08,
    g_pc_gimg_off_s_proxmineammoimage = 0xD14,
    g_pc_gimg_off_s_tankammoimage = 0xD20,
    g_pc_gimg_off_s_crosshairimage = 0xD2C,
    g_pc_gimg_off_s_betacrosshairimage = 0xD38,
    g_pc_gimg_off_s_glassoverlayimage = 0xD44,
    g_pc_gimg_off_s_monitorimages = 0xD5C,
    g_pc_gimg_off_s_skywaterimages = 0xFB4,
    g_pc_gimg_off_s_mainfolderimages = 0xFD8,
    g_pc_gimg_off_s_mpradarimages = 0x1020,
    g_pc_gimg_off_s_mpcharselimages = 0x102C,
    g_pc_gimg_off_s_mpstageselimages = 0x132C,
    g_pc_gimg_off_globalDL_0x000 = 0x0,
    g_pc_gimg_off_globalDL_0x078 = 0x78,
    g_pc_gimg_off_globalDL_0x120 = 0x120,
    g_pc_gimg_off_globalDL_0x1c8 = 0x1C8,
    g_pc_gimg_off_globalDL_0x270 = 0x270,
    g_pc_gimg_off_globalDL_0x318 = 0x318,
    g_pc_gimg_off_globalDL_0x3c0 = 0x3C0,
    g_pc_gimg_off_globalDL_0x468 = 0x468,
    g_pc_gimg_off_globalDL_0x510 = 0x510,
    g_pc_gimg_off_globalDL_0x5b8 = 0x5B8,
    g_pc_gimg_off_globalDL_0x660 = 0x660,
    g_pc_gimg_off_globalDL_0x708 = 0x708,
    g_pc_gimg_off_globalDL_0x7b0 = 0x7B0,
    g_pc_gimg_off_globalDL_0x858 = 0x858,
    g_pc_gimg_off_globalDL_0x900 = 0x900,
    g_pc_gimg_off_globalDL_0x9a8 = 0x9A8,
    g_pc_gimg_off_globalDL_0xa50 = 0xA50
};
#define GIMG_OFF(sym) (0x02000000u + g_pc_gimg_off_##sym) /* == N64 (u32)&sym */
#else
#define GIMG_OFF(sym) ((u32)&(sym))
#endif

#endif
/* THE MP ARENA PHOTOS FROM THE CART. s_mpstageselimages is compiled in (17
 * photos); a mod that adds arenas grows the cart's copy (Tournament Edition:
 * 71). The cart's own texReset says where it is: the Globalimagetable ROM
 * start it romCopies from (lui/addiu at 7F0CC000/7F0CC008) and the photo
 * table's offset in the segment (7F0CC29C/7F0CC2A4, 0x0200xxxx). The entries
 * (12-byte sImageTableEntry, big-endian) are copied into a host array on
 * every texReset - texSelect overwrites each index with a pointer in place.
 * port_mp_photo_count bounds a row's photo (front.c portMpStagePhoto). A
 * cart whose code no longer has those pairs keeps the compiled photos. */
#define PORT_MP_PHOTOS_CAP 128
s32 port_mp_photo_count = 17;
static sImageTableEntry sPortMpPhotos[PORT_MP_PHOTOS_CAP];

static void portMpPhotosFromRom(void)
{
    static u32 logged;
    u32 romsize = 0, seg, ofs, n = 0, differ = 0;
    int ok1 = 1, ok2 = 1;
    const u8 *rom = romdataRom(&romsize);

    port_mp_photo_count = 17;
    if (rom == NULL || !romdataCdataEnabled())
    {
        return;
    }
    seg = romdataCodeLuiAddiu(0x7F0CC000u, 0x7F0CC008u, &ok1);
    ofs = romdataCodeLuiAddiu(0x7F0CC29Cu, 0x7F0CC2A4u, &ok2);
    if (!ok1 || !ok2 || (ofs >> 24) != 0x02u || seg + (ofs & 0xFFFFFFu) >= romsize)
    {
        if (!logged++)
        {
            portConLogf("ge: romdata: MP photos: this cart's texReset no longer has the stock address pairs - compiled photos kept\n");
        }
        return;
    }
    {
        const u8 *p = rom + seg + (ofs & 0xFFFFFFu);
        while (n < PORT_MP_PHOTOS_CAP && p + 12 <= rom + romsize && p[5] == 0x2C && p[4] != 0 && p[0] == 0 && p[1] == 0)
        {
            sImageTableEntry *e = &sPortMpPhotos[n];
            e->index = ((u32) p[2] << 8) | p[3];
            e->width = p[4];
            e->height = p[5];
            e->level = p[6];
            e->format = p[7];
            e->depth = p[8];
            e->flagsS = p[9];
            e->flagsT = p[10];
            e->pad = p[11];
            if (n < 17 && e->index != (((const sImageTableEntry *) &s_mpstageselimages)[n].index))
            {
                differ++;
            }
            n++;
            p += 12;
        }
    }
    if (n < 17)
    {
        if (!logged++)
        {
            portConLogf("ge: romdata: MP photos: only %u entries at ROM 0x%X - compiled photos kept\n", n, seg + (ofs & 0xFFFFFFu));
        }
        return;
    }
    mpstageselimages = sPortMpPhotos;
    port_mp_photo_count = (s32) n;
    if (!logged++)
    {
        portConLogf("ge: romdata: MP photos: %u from the cart (ROM 0x%X)%s\n", n, seg + (ofs & 0xFFFFFFu),
                    (n == 17 && differ == 0) ? ", identical to the compiled 17" : " - differs from the compiled 17");
    }
}

void texReset(void)
{
    u32 size;
    s32 i;

    /* The PC texture bank is compiled in and texLoad/texSelect overwrite its ids
     * with pointers in place, so snapshot the pristine bytes on first call and
     * restore them on every later stage load (otherwise the second load reads
     * pointers as ids and crashes). The bounds rely on oddtextures.c being one
     * TU built -fno-toplevel-reorder, contiguous from s_mpstageselimages to
     * globalDL_0x000 (+0x78). */
    {
        extern void *s_mpstageselimages;
        extern Gfx *globalDL_0x000;
        static u8 *pristine;
#ifdef PORT
        /* round 7b: clang keeps source order, so take the TU's real extent */
        extern void portOddTexturesRange(unsigned char **lo, unsigned char **hi); /* oddtextures.c */
        u8 *lo, *hi;
        portOddTexturesRange(&lo, &hi);
#else
        u8 *lo = (u8 *) &s_mpstageselimages;
        u8 *hi = (u8 *) &globalDL_0x000 + 0x78;
#endif

        if (pristine == NULL) {
            pristine = malloc(hi - lo);
            if (pristine != NULL) {
                memcpy(pristine, lo, hi - lo);
            }
        } else {
            memcpy(lo, pristine, hi - lo);
        }
    }

    /* then THIS cart's sImageTableEntry records over the compiled ones
     * (port/src/global_images.c): a mod's own icon sizes and texture numbers */
    {
        portGlobalImagesServe();
    }

    /* Stage boundary = the moment pool addresses start getting recycled
     * with new pixels; fast3d's address-keyed texture cache must drop its
     * entries or stale GL textures surface (post-mission menu cursor drew the
     * COPY icon). See gfx_texture_cache_clear_c. */
    {
        gfx_texture_cache_clear_c();
    }

    size = (u32)&_GlobalimagetableSegmentEnd - (u32)&_GlobalimagetableSegmentStart;
    pGlobalimagetable = mempAllocBytesInBank(size + 0x1000, MEMPOOL_STAGE);
#ifdef PORT
    /* Page-align at GUEST width and rebase: the (u32) truncation is lossless
     * inside the guest window, but the result is a guest address. */
    pGlobalimagetable = GUEST_PTR(((u32)pGlobalimagetable + 0xFFFU) & 0xFFFFF000);
#else
    pGlobalimagetable = ((u32)pGlobalimagetable + 0xFFFU) & 0xFFFFF000;
#endif

    romCopy(pGlobalimagetable, &_GlobalimagetableSegmentRomStart, size);

    /* PORT: oddtextures.c is compiled in, so &s_*image and &globalDL_* below
     * are already real addresses -- no segment rebase. */
    globalbank_rdram_offset = 0;
#ifndef PORT
    genericimage = (void *) (globalbank_rdram_offset + (u32)&s_genericimage);
    impactimages = (void *) (globalbank_rdram_offset + (u32)&s_impactimages);
    explosion_smokeimages = (void *) (globalbank_rdram_offset + (u32)&s_explosion_smokeimages);
    scattered_explosions = (void *) (globalbank_rdram_offset + (u32)&s_scattered_explosions);
    flareimage1 = (void *) (globalbank_rdram_offset + (u32)&s_flareimage1);
    flareimage2 = (void *) (globalbank_rdram_offset + (u32)&s_flareimage2);
    flareimage3 = (void *) (globalbank_rdram_offset + (u32)&s_flareimage3);
    flareimage4 = (void *) (globalbank_rdram_offset + (u32)&s_flareimage4);
    flareimage5 = (void *) (globalbank_rdram_offset + (u32)&s_flareimage5);
    ammo9mmimage = (void *) (globalbank_rdram_offset + (u32)&s_ammo9mmimage);
    rifleammoimage = (void *) (globalbank_rdram_offset + (u32)&s_rifleammoimage);
    shotgunammoimage = (void *) (globalbank_rdram_offset + (u32)&s_shotgunammoimage);
    knifeammoimage = (void *) (globalbank_rdram_offset + (u32)&s_knifeammoimage);
    glaunchammoimage = (void *) (globalbank_rdram_offset + (u32)&s_glammoimage);
    rocketammoimage = (void *) (globalbank_rdram_offset + (u32)&s_rocketammoimage);
    genericmineammoimage = (void *) (globalbank_rdram_offset + (u32)&s_genericmineammoimage);
    grenadeammoimage = (void *) (globalbank_rdram_offset + (u32)&s_grenadeammoimage);
    magnumammoimage = (void *) (globalbank_rdram_offset + (u32)&s_magnumammoimage);
    goldengunammoimage = (void *) (globalbank_rdram_offset + (u32)&s_goldengunammoimage);
    remotemineammoimage = (void *) (globalbank_rdram_offset + (u32)&s_remotemineammoimage);
    timedmineammoimage = (void *) (globalbank_rdram_offset + (u32)&s_timedmineammoimage);
    proxmineammoimage = (void *) (globalbank_rdram_offset + (u32)&s_proxmineammoimage);
    tankammoimage = (void *) (globalbank_rdram_offset + (u32)&s_tankammoimage);
    crosshairimage = (void *) (globalbank_rdram_offset + (u32)&s_crosshairimage);
    betacrosshairimage = (void *) (globalbank_rdram_offset + (u32)&s_betacrosshairimage);
    glassoverlayimage = (void *) (globalbank_rdram_offset + (u32)&s_glassoverlayimage);
    monitorimages = (void *) (globalbank_rdram_offset + (u32)&s_monitorimages);
    skywaterimages = (void *) (globalbank_rdram_offset + (u32)&s_skywaterimages);
    mainfolderimages = (void *) (globalbank_rdram_offset + (u32)&s_mainfolderimages);
    mpradarimages = (void *) (globalbank_rdram_offset + (u32)&s_mpradarimages);
    mpcharselimages = (void *) (globalbank_rdram_offset + (u32)&s_mpcharselimages);
    mpstageselimages = (void *) (globalbank_rdram_offset + (u32)&s_mpstageselimages);

#endif
#ifdef PORT
    /* Round 3: keep Midas's design on 64-bit -- oddtextures.c is compiled in
     * (native words, snapshot/restore above), so every s_*image / globalDL_*
     * is used through its own address. The x86 arm's `0 + (u32)&sym` would
     * truncate an exe .data pointer here (rule 4). The donor's D39/D68 form
     * (GUEST_PTR(pGlobalimagetable copy + GIMG_OFF(sym)) over the ROM copy)
     * needs gimgFixupGlobalimagetable, a round-7 stub (R3), so it is not used;
     * GIMG_OFF stays for reference. */
#define GIMG_PTR(sym) ((void *)&(sym))
    globalbank_rdram_offset = 0;
    genericimage = (void *) GIMG_PTR(s_genericimage);
    impactimages = (void *) GIMG_PTR(s_impactimages);
    explosion_smokeimages = (void *) GIMG_PTR(s_explosion_smokeimages);
    scattered_explosions = (void *) GIMG_PTR(s_scattered_explosions);
    flareimage1 = (void *) GIMG_PTR(s_flareimage1);
    flareimage2 = (void *) GIMG_PTR(s_flareimage2);
    flareimage3 = (void *) GIMG_PTR(s_flareimage3);
    flareimage4 = (void *) GIMG_PTR(s_flareimage4);
    flareimage5 = (void *) GIMG_PTR(s_flareimage5);
    ammo9mmimage = (void *) GIMG_PTR(s_ammo9mmimage);
    rifleammoimage = (void *) GIMG_PTR(s_rifleammoimage);
    shotgunammoimage = (void *) GIMG_PTR(s_shotgunammoimage);
    knifeammoimage = (void *) GIMG_PTR(s_knifeammoimage);
    glaunchammoimage = (void *) GIMG_PTR(s_glammoimage);
    rocketammoimage = (void *) GIMG_PTR(s_rocketammoimage);
    genericmineammoimage = (void *) GIMG_PTR(s_genericmineammoimage);
    grenadeammoimage = (void *) GIMG_PTR(s_grenadeammoimage);
    magnumammoimage = (void *) GIMG_PTR(s_magnumammoimage);
    goldengunammoimage = (void *) GIMG_PTR(s_goldengunammoimage);
    remotemineammoimage = (void *) GIMG_PTR(s_remotemineammoimage);
    timedmineammoimage = (void *) GIMG_PTR(s_timedmineammoimage);
    proxmineammoimage = (void *) GIMG_PTR(s_proxmineammoimage);
    tankammoimage = (void *) GIMG_PTR(s_tankammoimage);
    crosshairimage = (void *) GIMG_PTR(s_crosshairimage);
    betacrosshairimage = (void *) GIMG_PTR(s_betacrosshairimage);
    glassoverlayimage = (void *) GIMG_PTR(s_glassoverlayimage);
    monitorimages = (void *) GIMG_PTR(s_monitorimages);
    skywaterimages = (void *) GIMG_PTR(s_skywaterimages);
    mainfolderimages = (void *) GIMG_PTR(s_mainfolderimages);
    mpradarimages = (void *) GIMG_PTR(s_mpradarimages);
    mpcharselimages = (void *) GIMG_PTR(s_mpcharselimages);
    mpstageselimages = (void *) GIMG_PTR(s_mpstageselimages);
    {
        /* the served arrays read ONE contiguous copy of the cart's table, as
         * the N64 segment is (port/src/global_images.c) */
        portGlobalImagesPoint();
    }
    portMpPhotosFromRom();

    texLoadFromDisplayList(GIMG_PTR(globalDL_0x000), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x078), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x120), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x1c8), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x270), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x318), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x3c0), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x468), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x510), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x5b8), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x660), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x708), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x7b0), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x858), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x900), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0x9a8), 0);
    texLoadFromDisplayList(GIMG_PTR(globalDL_0xa50), 0);
#else
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x000, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x078, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x120, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x1c8, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x270, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x318, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x3c0, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x468, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x510, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x5b8, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x660, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x708, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x7b0, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x858, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x900, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0x9a8, 0);
    texLoadFromDisplayList(globalbank_rdram_offset + (u32)&globalDL_0xa50, 0);
#endif

    texLoad(genericimage, 0);

    for (i=0; i < 6; i++)
    {
        texLoad(&explosion_smokeimages[i], 0);
    }

    for (i=0; i < 5; i++)
    {
        texLoad(&scattered_explosions[i], 0);
    }

#ifdef PORT
    /* D68: explosion.c executes the compiled globalDL_0xNNN shadows via
     * g_ExplosionDisplayLists[]; copy the IMAGESEG words that texLoad()
     * patched in the ROM copy over into those arrays. */
    gimgSyncCompiledGlobalDLs((u8 *)pGlobalimagetable);
#endif
}
