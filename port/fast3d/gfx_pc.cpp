#define NOMINMAX

#include <cmath>
#include "port_util.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cassert>
#include <cstdio>

#include <map>
#include <chrono>
#include <set>
#include <unordered_map>
#include <vector>
#include <list>
#include <deque>
#include <stack>
#include <string>
#include <iostream>
#include <memory>
#include <limits>
#include <atomic>
#include <mutex>
#include <algorithm>
/* gfx_sp_vertex's 4-wide transform: only where scalar float math is SSE too
 * (x86-64, or -mfpmath=sse as both Linux/MinGW widths build), so each lane
 * rounds exactly as the scalar expression did */
#if defined(__SSE_MATH__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#define GE_VTX_SSE 1
#endif

#ifndef _LANGUAGE_C
#define _LANGUAGE_C
#endif
#include <PR/gbi.h>
#include "gbiex_compat.h" // PD EXT opcodes/bits absent from GE's gbi.h

#include "platform.h"

#include "gfx_pc.h"
#include "gfx_cc.h"
#include "gfx_window_manager_api.h"
#include "gfx_rendering_api.h"
#include "gfx_screen_config.h"
#include "port_fonts.h" /* the player's own fonts in place of the cart's */
#include "port_hostptr.h" /* PORT_IS_HOST_ADDR: the Xbox image sits below 0x10000000 */
#if defined(PLATFORM_64BIT)
#include "guestmem.h"     /* GUEST_PTR: 32-bit guest addresses in GBI words (round 6) */
#include "port_segaddr.h" /* portSegAddr64 / portSegBase64: seg_addr and G_MW_SEGMENT */
#include "texpack.h"      /* round 11: texture packs + the XBLA layer (port/apple/texpack.c) */
#include "hdmesh.h"       /* round 12: G_HDMESH_EXT (donor Route B, D-120) */
#include "gfx_hdgpu.h"     /* round 29: the G_HDMESH_EXT GPU route (docs/port-ios/39) */
#include "chrlight.h"     /* round 12: G_CHRLIGHT_EXT (donor round 32c, D-300) */
#endif

#include "gfx_pc_internal.h"

#include "gfx_dxlu.inl"

#include "gfx_combiner.inl"

#include "gfx_texture.inl"

#include "gfx_geometry.inl"

#include "gfx_roomcache.inl"

#include "gfx_tri.inl"

#include "gfx_rdp_state.inl"

#include "gfx_rect.inl"

#include "gfx_sky.inl"

#include "gfx_interp.inl"

static void gfx_sp_reset() {
    rsp.modelview_matrix_stack_size = 1;
    rsp.current_num_lights = 2;
    rsp.lights_changed = true;
#if defined(GE_VISION_3D)
    /* the top of every eye's walk (PD 0030): both eyes read the same tags
     * from the same starting state */
    gfx_stereo_reset_classes();
#endif
}

extern "C" void gfx_get_dimensions(uint32_t* width, uint32_t* height, int32_t* posX, int32_t* posY) {
    gfx_wapi->get_dimensions(width, height, posX, posY);
}

extern "C" void gfx_init(const GfxInitSettings *settings) {
    gfx_wapi = settings->wapi;
    gfx_rapi = settings->rapi;
    gfx_wapi->init(&settings->window_settings);
    gfx_rapi->init();
    gfx_rapi->update_framebuffer_parameters(0, settings->window_settings.width, settings->window_settings.height, 1, false, true, true, true);
    gfx_current_dimensions.internal_mul = 1;
    gfx_current_game_window_viewport.width = gfx_current_dimensions.width = settings->window_settings.width;
    gfx_current_game_window_viewport.height = gfx_current_dimensions.height = settings->window_settings.height;
    game_framebuffer = gfx_rapi->create_framebuffer();
    game_framebuffer_msaa_resolved = gfx_rapi->create_framebuffer();

    if (gfx_msaa_level > 1 && !gfx_framebuffers_enabled) {
        sysLogPrintf(LOG_WARNING, "F3D: MSAA set to %d, but framebuffers are not available; disabling", gfx_msaa_level);
        gfx_msaa_level = gfx_msaa_user = 1;
    }

    for (int i = 0; i < 16; i++) {
        segmentPointers[i] = 0;
    }

    rsp.lookat[0].dir[0] = rsp.lookat[1].dir[1] = 0x7F;
    rsp.current_lookat_coeffs[0][0] = rsp.current_lookat_coeffs[1][1] = 1.f;
    rsp.lookat_enabled = true;
}

extern "C" void gfx_destroy(void) {
    // TODO: should also destroy rapi and wapi, and any other resources acquired in fast3d

    // Texture cache and loaded textures store references to Resources which need to be unreferenced.
    gfx_texture_cache_clear();
}

extern "C" struct GfxRenderingAPI* gfx_get_current_rendering_api(void) {
    return gfx_rapi;
}

extern "C" int portPillarboxFrame(void);   /* video.c */
extern int g_GfxPresentX, g_GfxPresentW;    /* gfx_opengl.cpp: the window rect a present lands in, 0 width = all */
extern "C" uint32_t gfx_real_window_width;  /* the real window width while a pillarbox narrows the logical one (video.c mouse maps) */
uint32_t gfx_real_window_width = 0;

#if defined(PLATFORM_64BIT)
extern "C" void geTickProfFrameBegin(void); /* port/apple/tickprof.c (round 18) */
#endif
#ifdef GE_IOS
extern "C" void geIosPacingNoteRenderStart(void); /* app/ios/GEPacing.m (round 18) */
extern "C" void geIosPacingNoteDraws(uint32_t draws, uint32_t tris); /* round 28 (doc 38 item 3) */
extern "C" uint32_t gfx_gl_draws, gfx_gl_tris;     /* gfx_opengl.cpp */
#endif
extern "C" void gfx_start_frame(void) {
#if defined(PLATFORM_64BIT)
    /* Round 18: per-frame cost (tickprof.c), and on iOS the pacing log's
     * `build` start - videoStartFrame never runs under the render thread
     * (tickhz != 60), so a 120 Hz sim read a stale start and `build` grew
     * without bound. */
    geTickProfFrameBegin();
#endif
#ifdef GE_IOS
    {   /* round 28: the frame just finished drew this many GL calls (scene,
         * retained, decal passes; not the VI post passes) */
        static uint32_t last_draws = 0, last_tris = 0;
        const uint32_t d = gfx_gl_draws, t = gfx_gl_tris;
        geIosPacingNoteDraws(d - last_draws, t - last_tris);
        last_draws = d;
        last_tris = t;
    }
    geIosPacingNoteRenderStart();
#endif
    gfx_line_mode = (gfx_line_mode_req.load() != 0 && gfx_framebuffers_enabled) ? 1u : 0u;
#if defined(PLATFORM_64BIT)
    {
        /* Round 11 (XBLA step 2; the donor's round 19c D-095 block): a pack
         * selected, switched off or rebuilt drops every cached texture, so
         * the next bind re-imports through the new index; and the switch the
         * import_texture() hot path reads is sampled here, once a frame.
         * Never clears while there is no pack and no XBLA layer. */
        static uint32_t seen_serial = 0;
        static bool was_active = false;
        static uint32_t frames = 0;
        const uint32_t ser = texpackSerial();
        if (ser != seen_serial) {
            const bool active = texpackActive() != 0;
            if (active || was_active) {
                ge_state_serial++;
                gfx_texture_cache_clear();
            }
            was_active = active;
            seen_serial = ser;
        }
        ge_texpack_on = texpackActive() != 0;
        if (ge_texpack_on && (++frames % 600) == 0) {
            uint32_t dec = 0, kh = 0, kmb = 0;
            uint64_t dus = 0;
            texpackGetStats(&dec, &kh, &dus, &kmb);
            uint32_t capped = 0, largest_kb = 0;
            int32_t max_dim = 0;
            texpackGetCapStats(&capped, &max_dim, &largest_kb);   /* round 38 */
            sysLogPrintf(LOG_NOTE, "texpack: frame %u: %u pack + %u XBLA uploads (%u font glyphs), %u PNG decodes "
                         "(%.1f ms), %u from memory (%u MB kept), %.1f ms in lookups; "
                         "%u decoded smaller (max dim %d), largest decode %.1f MB",
                         (unsigned)frames, gfx_texpack_hits, gfx_texpack_xbla_hits, gfx_texpack_glyph_hits, dec,
                         (double)dus / 1000.0, kh, kmb, (double)gfx_texpack_us / 1000.0,
                         capped, (int)max_dim, (double)largest_kb / 1024.0);
            if (texpackAsyncEnabled()) {
                /* round 40: the decode worker. "PNG decodes (ms)" above
                 * counts every decode but times only the render thread's */
                uint32_t q = 0, qa = 0, d = 0, x = 0, f = 0, w = 0, wasted = 0;
                uint64_t wus = 0;
                texpackGetAsyncStats(&q, &qa, &d, &x, &f, &wus, &w, &wasted);
                sysLogPrintf(LOG_NOTE, "texpack: frame %u: async: %u queued (%u ahead), %u decoded, "
                             "%u swapped, %u discarded (%u stale entries, %u ahead unused), %u failed, "
                             "worker %.1f ms, %u waiting, %u entries waiting, pump %.1f ms",
                             (unsigned)frames, q, qa, d, gfx_tp_swapped, x + gfx_tp_stale, gfx_tp_stale, wasted,
                             f, (double)wus / 1000.0, w, (unsigned)ge_tp_queue.size(),
                             (double)gfx_tp_pump_us / 1000.0);
            }
        }
    }
#endif
    gfx_msaa_level = gfx_line_mode ? std::max<uint32_t>(gfx_msaa_user, 4u) : gfx_msaa_user;
    gfx_n64_aa = gfx_line_mode ? 1u : gfx_n64_aa_user;
    if (!gfx_async_mode) { /* async: the main thread pumps events via gfx_poll_events */
        gfx_wapi->handle_events();
    }
    gfx_wapi->get_dimensions(&gfx_current_window_dimensions.width, &gfx_current_window_dimensions.height,
                             &gfx_current_window_position_x, &gfx_current_window_position_y);

    if (gfx_current_window_dimensions.height == 0) {
        // Avoid division by zero
        gfx_current_window_dimensions.height = 1;
    }

    gfx_current_window_dimensions.aspect_ratio = (float)gfx_current_window_dimensions.width / gfx_current_window_dimensions.height;

    /* Pillarbox (video.c portPillarboxFrame): the frame is laid out in a
     * centred 4:3 of the window, so the logical window shrinks to it, the game
     * viewport is offset into the middle (gfx_adjust_viewport_or_scissor), the
     * window framebuffer keeps its real size (its clear blacks the sides), and
     * presents land in the same rect (g_GfxPresentX/W). */
    gfx_current_game_window_viewport.x = 0;
    g_GfxPresentX = 0;
    g_GfxPresentW = 0;
    gfx_real_window_width = gfx_current_window_dimensions.width;
    if (portPillarboxFrame()) {
        const uint32_t w43 = (uint32_t) std::lround((float) gfx_current_window_dimensions.height * 4.0f / 3.0f) & ~1u;

        if (w43 >= 4 && w43 + 2 <= gfx_current_window_dimensions.width) {
            const uint32_t x0 = (gfx_current_window_dimensions.width - w43) / 2;

            gfx_current_window_dimensions.width = w43;
            gfx_current_window_dimensions.aspect_ratio = (float) w43 / (float) gfx_current_window_dimensions.height;
            gfx_current_game_window_viewport.x = (int16_t) x0;
            g_GfxPresentX = (int) x0;
            g_GfxPresentW = (int) w43;
        }
    }

    gfx_current_dimensions = gfx_current_window_dimensions;

    gfx_current_game_window_viewport.width = gfx_current_dimensions.width;
    gfx_current_game_window_viewport.height = gfx_current_dimensions.height;

    /* GE "Low Res": render at 240 lines, scaled up to the window at present.
     * The width follows the window aspect, and the game window viewport stays
     * the real window, so the different_size framebuffer path below does the
     * rest. */
    /* Low Res setting is a line count: 240 "HW" (the original setting), 480,
     * 720, 1080, or 0 for the window's own resolution. It is only ever a
     * downscale, so a window shorter than the setting renders at the window. */
    if (gfx_low_res != 0 && gfx_framebuffers_enabled && gfx_current_window_dimensions.height > gfx_low_res) {
        const uint32_t lines = gfx_low_res;
        uint32_t w = (uint32_t) std::lround((float) lines * gfx_current_window_dimensions.aspect_ratio);
        w &= ~1u; /* even width keeps the blit clean */
        if (w < lines * 4u / 3u) {
            w = lines * 4u / 3u;
        }
        gfx_current_dimensions.width = w;
        gfx_current_dimensions.height = lines;
        gfx_current_dimensions.aspect_ratio = (float) w / (float) lines;
    }

    /* GE per-player windows: the frame framebuffer gets twice the largest
     * window (2P: twice its height only, the halves are full width), capped at
     * the GL texture limit, so no player's part is blown up at present. The
     * logical aspect stays the main window's (Low Res is overridden: this is
     * about density). */
    s_PwFrameCount = gfx_player_windows_active();
    s_PwFrame = gfx_framebuffers_enabled && s_PwFrameCount >= 2;
    if (s_PwFrame) {
        uint32_t maxw = 1, maxh = 1;
        s_PwPillar = portPillarboxFrame() != 0;
        uint32_t cap = (uint32_t) gfx_rapi->get_max_texture_size();
        if (cap < 1024 || cap > 8192) {
            cap = 8192;
        }
        for (int i = 0; i < s_PwFrameCount && i < 4; i++) {
            uint32_t w = 0, h = 0;
            if (i == 0) {
                w = gfx_current_window_dimensions.width; /* the logical main window (pillarbox applied) */
                h = gfx_current_window_dimensions.height;
            } else {
                gfx_player_window_dims(i, &w, &h);
                if (s_PwPillar) { /* the centred 4:3 of that window, as the main's above */
                    const uint32_t w43 = (uint32_t) std::lround((float) h * 4.0f / 3.0f) & ~1u;
                    if (w43 >= 4 && w43 + 2 <= w) {
                        w = w43;
                    }
                }
            }
            if (w == 0) { w = 1; }
            if (h == 0) { h = 1; }
            s_PwWinW[i] = w;
            s_PwWinH[i] = h;
            s_PwWinAspect[i] = (float) w / (float) h;
            maxw = std::max(maxw, w);
            maxh = std::max(maxh, h);
        }
        for (int i = s_PwFrameCount; i < 4; i++) {
            s_PwWinW[i] = s_PwWinW[0];
            s_PwWinH[i] = s_PwWinH[0];
            s_PwWinAspect[i] = s_PwWinAspect[0];
        }
        const uint32_t fbw = std::min(cap, (s_PwFrameCount == 2 ? maxw : maxw * 2u) & ~1u);
        const uint32_t fbh = std::min(cap, (maxh * 2u) & ~1u);
        gfx_current_dimensions.width = fbw;
        gfx_current_dimensions.height = fbh;
    }

    if (gfx_current_dimensions.height != gfx_prev_dimensions.height) {
        for (auto& fb : framebuffers) {
            uint32_t width, height, msaa;
            if (fb.second.autoresize) {
                if (fb.second.upscale) {
                    width = fb.second.orig_width;
                    height = fb.second.orig_height;
                    gfx_adjust_width_height_for_scale(width, height);
                } else {
                    // assume this is a fullscreen fb
                    width = gfx_current_dimensions.width;
                    height = gfx_current_dimensions.height;
                }
                if (width != fb.second.applied_width || height != fb.second.applied_height) {
                    gfx_rapi->update_framebuffer_parameters(fb.first, width, height, 1, true, true, true, true);
                    fb.second.applied_width = width;
                    fb.second.applied_height = height;
                }
            }
        }
    }
    gfx_prev_dimensions = gfx_current_dimensions;

    bool different_size = gfx_current_dimensions.width != gfx_current_game_window_viewport.width ||
                          gfx_current_dimensions.height != gfx_current_game_window_viewport.height ||
                          s_PwFrame; /* player windows always present from the frame framebuffer */
    if (gfx_framebuffers_enabled && (different_size || gfx_msaa_level > 1)) {
        game_renders_to_framebuffer = true;
        if (different_size) {
            /* opengl_invert_y = FALSE: invert_y flips rendered geometry per
             * draw but set_scissor/set_viewport pass y to GL uncompensated, so
             * the per-room portal scissors (bg.c bgScissorCurrentPlayerView)
             * clipped the wrong band at low res. Nothing samples this
             * framebuffer as a texture, so render upright and everything
             * agrees. */
            gfx_rapi->update_framebuffer_parameters(game_framebuffer, gfx_current_dimensions.width,
                                                    gfx_current_dimensions.height, gfx_msaa_level, false, true, true,
                                                    true);
        } else {
            // MSAA framebuffer needs to be resolved to an equally sized target when complete, which must therefore
            // match the window size
            gfx_rapi->update_framebuffer_parameters(game_framebuffer, gfx_current_window_dimensions.width,
                                                    gfx_current_window_dimensions.height, gfx_msaa_level, false, true,
                                                    true, true);
        }
        if (gfx_msaa_level > 1 && different_size) {
            gfx_rapi->update_framebuffer_parameters(game_framebuffer_msaa_resolved, gfx_current_dimensions.width,
                                                    gfx_current_dimensions.height, 1, false, false, false, false);
        }
    } else {
        game_renders_to_framebuffer = false;
    }

    fbActive = 0;

    s_GePresentAspect = gfx_current_dimensions.aspect_ratio;
    // update aspect scale and offset
    gfx_update_aspect_mode();
}

uint32_t num_dls = 0;

extern "C" unsigned long long g_PortGfxRunT0Us = 0; /* hitchlog.c: this frame's gfx_run start (gfx_sdl3.cpp) */

/* One eye's worth of frame - everything gfx_run did up to (not including)
 * the swap. `pass`: 0 = 2D (the whole frame, exactly as before), 1 = eye L,
 * 2 = eye R (Phase 6 M3, docs/port-ios/64 §2.3, PD patch 0030's gfx_run_eye).
 * The once-per-HOST-frame work - the window API's frame start, the backend's
 * frame start (frame_count, the HD-mesh upload drain), the shader prewarm
 * step, the three upload pumps and the texture-churn report - runs on pass 0
 * or 1 only; the once-per-frame STATS (room cache, hdmesh) run after the last
 * walk (pass 0 or 2). Everything else runs per eye, identically: both walks
 * read the same display list at the same game time, and slot 0 of the GL
 * backend is whichever eye is current (gfx_opengl.cpp ge_screen_fbo). */
static bool gfx_run_eye(Gfx* commands, int pass) {
#if defined(GE_VISION_3D)
    ge_walk_pass = pass;
#endif
    gfx_sp_reset();
    gfx_ge_sub_set(0, 0); /* a frame starts on the whole window (G_SUBSCREEN_EXT) */
    s_GeHudScale = 1.f;   /* ...and unscaled (G_HUDSCALE_EXT) */
    s_GeHudBracket = false;   /* a bracket never outlives its frame */
    s_GeRectFracPending = false;

    // puts("New frame");

    if (pass <= 1) {
        if (!gfx_wapi->start_frame()) {
            dropped_frame = true;
            return false;
        }
        dropped_frame = false;
    }
#if defined(GE_VISION_3D)
    if (pass >= 1) {
        /* per eye: the deferred-XLU eye constants and the decal pull re-derive */
        rsp_p_gen++;
        ge_state_serial++;
    }
    ge_stat_verts = 0;
#endif

    if (pass <= 1 && s_PwRectTail.load(std::memory_order_acquire) != s_PwRectHead.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lk(s_PwRectMtx); /* this frame's player rects */
        const unsigned head = s_PwRectHead.load(std::memory_order_relaxed);
        if (s_PwRectTail.load(std::memory_order_relaxed) != head) {
            s_PwRectCur = s_PwRectQ[head % PW_RECT_RING];
            s_PwRectHead.store(head + 1, std::memory_order_relaxed);
        }
    }

    gfx_rapi->update_framebuffer_parameters(0, gfx_real_window_width,   /* the REAL window: a pillarbox's logical one is narrower */
                                            gfx_current_window_dimensions.height, 1, false, true, true,
                                            !game_renders_to_framebuffer);
    if (pass <= 1) {
        gfx_rapi->start_frame();
    }
    gfx_rapi->start_draw_to_framebuffer(game_renders_to_framebuffer ? game_framebuffer : 0,
                                        (float)gfx_current_dimensions.height / SCREEN_HEIGHT);
    if (pass <= 1) { /* once per host frame, before eye L (docs/port-ios/66 §6) */
        gfx_shader_prewarm_step();
#if defined(PLATFORM_64BIT)
        gfx_resident_pump(); /* round 18 (D-316): the level's Bean pictures, uploaded once */
        gfx_upscale_pump();  /* round 37: last frame's new 2D textures, through xBR */
        gfx_texpack_pump();  /* round 40: pack pictures the decode worker finished */
#endif
        ge_texchurn_report();
    }
    /* clear DEPTH here too: gfx_dp_fill_rectangle swallows the game's own
     * z-buffer clear rects on the assumption the frame clear handled depth
     * - with color-only this left GL depth stale forever, killing the first
     * z-tested draw in menu context (the invisible cast/parade models). */
    gfx_rapi->clear_framebuffer(true, true);
    rdp.viewport_or_scissor_changed = true;
    rendering_state.viewport = {};
    ge_state_serial++;
    rendering_state.scissor = {};
    ge_state_serial++;
    gfx_dxlu_reset(); /* drop any deferred XLU leftovers from a dropped frame */
    roc_next_kind = 0;
#ifdef GE_XBOX
    ge_xbox_trace_dl = num_dls <= 2;
    ge_xbox_cmds = 0;
    if (ge_xbox_trace_dl) { portXboxTrace("dl: frame %u run begin (dl %p)", (unsigned)num_dls, (void*)commands); }
#endif
    gfx_run_dl(commands);
    gfx_ge_sub_set(0, 0); /* ...and ends on it, whatever the list left */
    if (!s_PwFrame) {
        s_GePresentAspect = gfx_current_dimensions.aspect_ratio;
    }
    if (pass != 1) { /* once per host frame, after its last walk */
        roc_frame_stats((unsigned)num_dls);
#if defined(PLATFORM_64BIT)
        gfx_hdm_frame_stats();
#endif
    }
#ifdef GE_XBOX
    if (ge_xbox_trace_dl) { portXboxTrace("dl: frame %u run end, %u commands", (unsigned)num_dls, ge_xbox_cmds); }
#endif
    gfx_flush();
    gfx_dxlu_draw(); /* frames with no 2D tail still need the sorted pass */
    gfxFramebuffer = 0;
    { /* GE HW pacing: the frame's RDP workload is complete - publish it */
        static unsigned hw_draws0;
        g_PortHwLoad.draws = g_PortGfxDraws - hw_draws0;
        hw_draws0 = g_PortGfxDraws;
        g_PortHwLoad.frame = num_dls;
        g_PortHwLoadLast = g_PortHwLoad;
        memset(&g_PortHwLoad, 0, sizeof(g_PortHwLoad));
    }

    {
        static int stats = -1;
        portEnvSet("GE_GFX_STATS", &stats);
        if (stats) {
#if defined(GE_VISION_3D)
            /* Phase 6 M3: per eye, tagged, with this walk's draws and verts -
             * the idempotence instrument (2D lines carry no eye= field) */
            fprintf(stderr, "gfx: task %u %stris sub=%u cliprej=%u culled=%u drawn=%u dbg=%u/%u/%u draws=%u verts=%u\n",
                    (unsigned)num_dls, pass == 1 ? "eye=L " : (pass == 2 ? "eye=R " : ""), ge_tris_submitted,
                    ge_tris_cliprej, ge_tris_culled, ge_tris_drawn, ge_dbg0, ge_dbg1, ge_dbg2,
                    g_PortHwLoadLast.draws, ge_stat_verts);
#else
            fprintf(stderr, "gfx: task %u tris sub=%u cliprej=%u culled=%u drawn=%u dbg=%u/%u/%u\n",
                    (unsigned)num_dls, ge_tris_submitted, ge_tris_cliprej, ge_tris_culled, ge_tris_drawn,
                    ge_dbg0, ge_dbg1, ge_dbg2);
#endif
        }
        ge_tris_submitted = ge_tris_cliprej = ge_tris_culled = ge_tris_drawn = 0;
        ge_dbg0 = ge_dbg1 = ge_dbg2 = 0;
    }

    gfx_ge_con2d_set(0, 0);   /* whatever the list left: the frame's own space */
#if defined(PLATFORM_64BIT)
    /* round 12 (docs/port-ios/21): the dev-only GE_EXT_PROBE harness's list,
     * drawn over the finished frame. The function is weak and lives in
     * port/apple/extprobe.c, which only the macOS video build compiles. */
    {
        const Gfx* probe = (const Gfx*)geExtProbeList();
        if (probe != NULL) {
            gfx_run_dl((Gfx*)probe);
            gfx_flush();
        }
    }
#endif
    if (game_renders_to_framebuffer) {
        if (s_PwFrame) {
            gfx_present_player_windows();
        } else {
            gfx_present_game_fb();
        }
    }

    gfx_rapi->end_frame();
#if defined(GE_VISION_3D)
    if (pass >= 1) {
        /* counted at the END of the walk: a dropped eye is not a rendered one */
        geVisionEyeNoteRender();
    }
#endif
    return true;
}

/* The host frame's tail: the swap (in 3D, the pair's ONE publish - the
 * compositor may only see a ring slot whose both eyes are finished) and the
 * periodic GL error poll. */
static void gfx_run_frame_tail(void) {
    gfx_wapi->swap_buffers_begin();
    { /* The upload path no longer asks glGetError per texture (gfx_opengl.cpp
       * upload_texture). Every ~2 s one check, right after the swap is queued (at the top of
       * a frame it waited a whole refresh, 8.3 ms measured; here the render
       * thread is about to wait for the next frame anyway): GL_OUT_OF_MEMORY means an
       * upload may have failed, so every texture re-imports; any other error
       * (a window move raises 0x502) is only logged. */
        static unsigned long long next_us;
        static unsigned logged;
        const unsigned long long now = portProfNow();
        static int poll_on = -1;
        if (poll_on < 0) {
            const char* e = getenv("GE_GLPOLL");
            poll_on = (e == NULL || atoi(e) != 0);
        }
        if (poll_on && gfx_rapi->poll_error != NULL && now >= next_us) {
            next_us = now + 2000000;
            const unsigned err = gfx_rapi->poll_error();
            if (err != 0 && logged < 16) {
                logged++;
                printf("ge: gfx: GL error 0x%04x in the last 2 s%s\n", err,
                       err == 0x0505 ? " (out of memory) - re-importing every texture" : "");
            }
            if (err == 0x0505) {
                gfx_texture_cache_clear();
            }
        }
    }
}

extern "C" void gfx_run(Gfx* commands) {
    const std::chrono::steady_clock::time_point ge_run_t0 = std::chrono::steady_clock::now();
    g_PortGfxRunT0Us = portProfNow();
    struct GeRunTimer {
        const std::chrono::steady_clock::time_point& t0;
        ~GeRunTimer() {
            g_PortGfxRunUs += (unsigned long long) std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0).count();
        }
    } ge_run_timer{ ge_run_t0 };

    ++num_dls;
    {
        static int hwcal = -1;
        if (hwcal < 0) {
            hwcal = getenv("GE_HWCAL") != NULL;
        }
        ge_hw_fill_wanted = hwcal || portTickHwPaceWanted() != 0;
    }
#if defined(GE_VISION_3D)
    if (geVisionEyesPerFrame() > 1) {
        /* Phase 6 M3 (PD D-049): both eyes per host frame, same display list,
         * same game time. BeginPair bounds the producer (in flight <= 2),
         * freezes the gun's convergence plane for both walks, selects eye L. */
        geVisionEyeBeginPair();
        /* the console (G_CONSOLE2D_EXT) presents early and leaves the frame on
         * the window: eye R starts from what gfx_start_frame set, as eye L did */
        const bool to_fb = game_renders_to_framebuffer;
        const struct GfxDimensions dims = gfx_current_dimensions;
        const float present_aspect = s_GePresentAspect;
        if (!gfx_run_eye(commands, 1)) {
            return;
        }
        game_renders_to_framebuffer = to_fb;
        gfx_current_dimensions = dims;
        s_GePresentAspect = present_aspect;
        geVisionSetEye(1 /* GE_EYE_RIGHT */);
        gfx_run_eye(commands, 2);
        gfx_run_frame_tail();
        return;
    }
#endif
    if (!gfx_run_eye(commands, 0)) {
        return;
    }
    gfx_run_frame_tail();
}

/* the framebuffer-rendered frame onto the window: at the frame's end, or early
 * for the console (G_CONSOLE2D_EXT) */
static void gfx_present_game_fb(void) {
    {
        gfx_rapi->start_draw_to_framebuffer(0, 1);
        gfx_rapi->clear_framebuffer(true, true);

        if (gfx_msaa_level > 1 && gfx_n64_aa && gfx_rapi->resolve_n64_aa != NULL) {
            /* N64 AA: the VI-style resolve reads the samples itself
             * and presents scaled (any size) - the whole MSAA branch below in one */
            gfx_rapi->resolve_n64_aa(0, game_framebuffer);
        } else if (gfx_msaa_level > 1) {
            bool different_size = gfx_current_dimensions.width != gfx_current_game_window_viewport.width ||
                                  gfx_current_dimensions.height != gfx_current_game_window_viewport.height;

            if (different_size) {
                gfx_rapi->resolve_msaa_color_buffer(game_framebuffer_msaa_resolved, game_framebuffer);
                gfxFramebuffer = (uintptr_t)gfx_rapi->get_framebuffer_texture_id(game_framebuffer_msaa_resolved);
                /* Low Res: nothing consumes gfxFramebuffer, so present by
                 * blitting the resolved image to the window, scaled (an MSAA
                 * source cannot scale directly, hence the same-size resolve
                 * first). The framebuffer is upright (invert_y false above), so
                 * no flip is needed here. */
                gfx_rapi->resolve_msaa_color_buffer(0, game_framebuffer_msaa_resolved);
            } else {
                gfx_rapi->resolve_msaa_color_buffer(0, game_framebuffer);
            }
        } else {
            gfxFramebuffer = (uintptr_t)gfx_rapi->get_framebuffer_texture_id(game_framebuffer);
            /* Low Res with msaa off (game_renders_to_framebuffer here means
             * different_size): scaled blit of the upright 240p frame */
            gfx_rapi->resolve_msaa_color_buffer(0, game_framebuffer);
        }
    }
}

/* sim thread (video.c), right before the frame is submitted */
extern "C" void gfx_player_view_rects_set(int count, const int32_t rects[4][4]) {
    GfxPlayerRects r;
    memset(&r, 0, sizeof(r));
    if (count < 0 || count > 4 || rects == NULL) {
        count = 0;
    }
    r.count = count;
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < 4; j++) {
            r.r[i][j] = rects[i][j];
        }
    }
    std::lock_guard<std::mutex> lk(s_PwRectMtx);
    const unsigned tail = s_PwRectTail.load(std::memory_order_relaxed);
    if (tail - s_PwRectHead.load(std::memory_order_relaxed) >= PW_RECT_RING) {
        s_PwRectHead.store(tail - PW_RECT_RING + 1, std::memory_order_relaxed); /* never drawn: drop the oldest */
    }
    s_PwRectQ[tail % PW_RECT_RING] = r;
    s_PwRectTail.store(tail + 1, std::memory_order_release);
}

/* player i's part of the frame framebuffer, GL pixels bottom-up: its native
 * rect through the viewport map (gfx_adjust_viewport_or_scissor, both edges
 * rounded), the whole frame when cloning or when it has no rect */
static void gfx_pw_src_rect(int i, int32_t out[4]) {
    const int32_t fw = (int32_t) gfx_current_dimensions.width;
    const int32_t fh = (int32_t) gfx_current_dimensions.height;
    out[0] = 0; out[1] = 0; out[2] = fw; out[3] = fh;
    if (s_PwRectCur.count <= 0 || i >= s_PwRectCur.count) {
        return;
    }
    const int32_t* r = s_PwRectCur.r[i];
    if (r[2] <= 0 || r[3] <= 0 || SCREEN_WIDTH <= 0 || SCREEN_HEIGHT <= 0) {
        return;
    }
    int32_t x0 = (int32_t) std::lround((float) r[0] * RATIO_X);
    int32_t x1 = (int32_t) std::lround((float) (r[0] + r[2]) * RATIO_X);
    int32_t y0 = (int32_t) std::lround((float) (SCREEN_HEIGHT - (r[1] + r[3])) * RATIO_Y);
    int32_t y1 = (int32_t) std::lround((float) (SCREEN_HEIGHT - r[1]) * RATIO_Y);
    x0 = std::clamp(x0, 0, fw); x1 = std::clamp(x1, 0, fw);
    y0 = std::clamp(y0, 0, fh); y1 = std::clamp(y1, 0, fh);
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    out[0] = x0; out[1] = y0; out[2] = x1; out[3] = y1;
}

/* the frame onto the main window (player 1's rect) and each player window
 * (its rect, the whole frame when cloning): the MSAA frame is resolved once to
 * game_framebuffer_msaa_resolved, then one scaled blit per window. The window
 * manager makes each window current on the shared context with vsync off and
 * ends with the main window current again. */
static void gfx_present_player_windows(void) {
    int src = game_framebuffer;
    if (gfx_msaa_level > 1) {
        if (gfx_n64_aa && gfx_rapi->resolve_n64_aa != NULL) {
            gfx_rapi->resolve_n64_aa(game_framebuffer_msaa_resolved, game_framebuffer);
        } else {
            gfx_rapi->resolve_msaa_color_buffer(game_framebuffer_msaa_resolved, game_framebuffer);
        }
        src = game_framebuffer_msaa_resolved;
    }
    gfxFramebuffer = (uintptr_t)gfx_rapi->get_framebuffer_texture_id(src);

    /* the player windows first, the main window last: its back buffer is
     * drawn after the context's last change of drawable, right before its
     * swap (Mesa's software GLX drops it across SDL_GL_MakeCurrent) */
    const int n = (gfx_rapi->present_rect != NULL && gfx_wapi->player_present_begin != NULL)
                      ? gfx_wapi->player_present_begin() : 0;
    for (int i = 1; i < n && i < 4; i++) {
        uint32_t w = 0, h = 0;
        if (!gfx_wapi->player_present_window(i, &w, &h) || w == 0 || h == 0) {
            continue;
        }
        gfx_rapi->update_framebuffer_parameters(0, w, h, 1, false, true, true, false);
        gfx_rapi->start_draw_to_framebuffer(0, 1);
        gfx_rapi->clear_framebuffer(true, true);
        {
            int32_t s[4];
            int dx0 = 0, dx1 = (int) w;
            if (s_PwPillar) { /* a pillarboxed frame: the centred 4:3 of this window too */
                const uint32_t w43 = (uint32_t) std::lround((float) h * 4.0f / 3.0f) & ~1u;
                if (w43 >= 4 && w43 + 2 <= w) {
                    dx0 = (int) ((w - w43) / 2);
                    dx1 = dx0 + (int) w43;
                }
            }
            gfx_pw_src_rect(i, s);
            gfx_rapi->present_rect(src, s[0], s[1], s[2], s[3], dx0, 0, dx1, (int) h);
        }
        gfx_wapi->player_present_swap(i);
    }
    if (n > 0) {
        gfx_wapi->player_present_end();
        /* back to the main window's framebuffer 0 */
        gfx_rapi->update_framebuffer_parameters(0, gfx_real_window_width, gfx_current_window_dimensions.height, 1,
                                                false, true, true, !game_renders_to_framebuffer);
    }

    /* the main window, as a present does today: into the pillarbox rect if any */
    gfx_rapi->start_draw_to_framebuffer(0, 1);
    gfx_rapi->clear_framebuffer(true, true);
    if (gfx_rapi->present_rect != NULL) {
        int32_t s[4];
        const int dx0 = g_GfxPresentW > 0 ? g_GfxPresentX : 0;
        const int dx1 = g_GfxPresentW > 0 ? g_GfxPresentX + g_GfxPresentW : (int) gfx_real_window_width;
        gfx_pw_src_rect(0, s);
        gfx_rapi->present_rect(src, s[0], s[1], s[2], s[3], dx0, 0, dx1, (int) gfx_current_window_dimensions.height);
    }
}

static void gfx_ge_con2d_set(uint32_t w, uint32_t h) {
    if (w != 0 && h != 0 && !gfx_ge_con2d) {
        if (game_renders_to_framebuffer) {
            /* present the frame now and draw the console onto the window at
             * its own resolution; the frame-end present is then skipped */
            if (s_PwFrame) {
                gfx_present_player_windows();
            } else {
                gfx_present_game_fb();
            }
            game_renders_to_framebuffer = false;
            gfx_current_dimensions = gfx_current_window_dimensions;
            s_GePresentAspect = gfx_current_dimensions.aspect_ratio;
            gfx_rapi->start_draw_to_framebuffer(0, (float) gfx_current_dimensions.height / (float) h);
        }
        gfx_ge_con2d_saved_w = gfx_current_native_viewport.width;
        gfx_ge_con2d_saved_h = gfx_current_native_viewport.height;
        gfx_ge_con2d_saved_aspect = gfx_current_native_aspect;
        gfx_current_native_viewport.width = w;
        gfx_current_native_viewport.height = h;
        gfx_current_native_aspect = (float) w / (float) h;
        gfx_ge_con2d = true;
    } else if ((w == 0 || h == 0) && gfx_ge_con2d) {
        gfx_current_native_viewport.width = gfx_ge_con2d_saved_w;
        gfx_current_native_viewport.height = gfx_ge_con2d_saved_h;
        gfx_current_native_aspect = gfx_ge_con2d_saved_aspect;
        gfx_ge_con2d = false;
    }
}

extern "C" void gfx_end_frame(void) {
    if (!dropped_frame) {
        gfx_rapi->finish_render();
        gfx_wapi->swap_buffers_end();
    }
}

#ifdef GE_IOS
static int s_ios_limiter_fps;
#endif
extern "C" void gfx_set_target_fps(int fps) {
#ifdef GE_IOS
    /* round 9c (R9B-3, docs/port-ios/18): no gfx frame limiter on iOS. The
     * shell's display-link credit gate (app/ios/GEPacing.m) is the present
     * clock, and the limiter is a second clock on the same thread that
     * busy-waits its last 1.5 ms (gfx_sdl3.cpp sync_framerate_with_timer). */
    {   /* GE_IOS_LIMITER=1: the A/B lever (doc 18 measured both) */
        static int allow = -1;
        if (allow < 0) {
            const char *e = getenv("GE_IOS_LIMITER");
            allow = (e != NULL && e[0] == '1');
        }
        if (!allow && fps != 0) {
            static int said = 0;
            if (!said) {
                said = 1;
                printf("ge: video: iOS: gfx limiter %d -> off (the display-link credit gate paces presents; GE_IOS_LIMITER=1 keeps it)\n", fps);
            }
            fps = 0;
        }
        s_ios_limiter_fps = fps;
    }
#endif
    gfx_wapi->set_target_fps(fps);
}

#ifdef GE_IOS
/* R31-4 (R9C-6): the limiter fps gfx_set_target_fps really handed the window
 * API, after the iOS override above, for video.c's config line. */
extern "C" int gfx_ios_limiter_fps(void) {
    return s_ios_limiter_fps;
}
#endif

/* interval: 0 off, 1 vsync, -1 adaptive (video.c videoSwapInterval) */
extern "C" void gfx_set_vsync(int interval) {
    if (interval > 1) {
        interval = 1;
    }
    if (gfx_async_mode) { /* SDL_GL_SetSwapInterval needs the context - latch for the render thread */
        gfx_async_pending_swapint.store(interval);
        return;
    }
    gfx_wapi->set_swap_interval(interval);
}

extern "C" void gfx_set_texture_filter(enum FilteringMode mode) {
    if (gfx_async_mode) { /* sim thread (watch rows / preset / console `set`): the texture cache,
                           * shader + combiner pools are the render thread's and the GL deletes
                           * need its context - latch for gfx_async_apply_pending, last value wins */
        gfx_async_pending_filter.store((int)mode);
        return;
    }
    gfx_set_texture_filter_now(mode);
}

extern "C" void gfx_set_aa(uint32_t msaa_level, uint32_t n64_aa) {
    if (gfx_async_mode) { /* sim thread (watch MSAA / Classic Mode rows, APPLY, console `set`): the
                           * render thread reads the pair at gfx_start_frame AND at the gfx_run tail -
                           * latch for gfx_async_apply_pending, last value wins */
        gfx_async_pending_aa.store((int)((msaa_level << 1) | (n64_aa ? 1u : 0u)));
        return;
    }
    gfx_msaa_level = gfx_msaa_user = msaa_level;
    gfx_n64_aa = gfx_n64_aa_user = n64_aa ? 1u : 0u;
}

extern "C" void gfx_set_line_mode(int32_t on) {
    gfx_line_mode_req.store(on ? 1 : 0);
}

static void gfx_set_texture_filter_now(enum FilteringMode mode) {
    gfx_texture_cache_clear();
    if (rendering_state.shader_program) {
        gfx_rapi->unload_shader(rendering_state.shader_program);
        rendering_state.shader_program = nullptr;
        ge_state_serial++;
    }
    gfx_rapi->clear_shaders();
    color_combiner_pool.clear();
    prev_combiner = color_combiner_pool.end();
    ge_comb_pool_gen++;
    ge_prewarm_next = 0; /* the listed programs compile again under the new filter */
    gfx_rapi->set_texture_filter(mode);
}

extern "C" int gfx_create_framebuffer(uint32_t width, uint32_t height, int upscale, int autoresize) {
    int fb = gfx_rapi->create_framebuffer();
    gfx_resize_framebuffer(fb, width, height, upscale, autoresize);
    return fb;
}

extern "C" void gfx_resize_framebuffer(int fb, uint32_t width, uint32_t height, int upscale, int autoresize) {
    uint32_t orig_width, orig_height;

    if (width && height) {
        // user-specified size
        orig_width = width;
        orig_height = height;
        if (upscale) {
            gfx_adjust_width_height_for_scale(width, height);
        }
        gfx_rapi->update_framebuffer_parameters(fb, width, height, 1, true, true, true, true);
    } else {
        // same size as main fb
        orig_width = width = gfx_current_dimensions.width;
        orig_height = height = gfx_current_dimensions.height;
        upscale = false;
        autoresize = true;
        gfx_rapi->update_framebuffer_parameters(fb, width, height, 1, true, true, true, true);
    }

    framebuffers[fb] = { orig_width, orig_height, width, height, (bool)upscale, (bool)autoresize };
}

extern "C" void gfx_set_framebuffer(int fb, float noise_scale) {
    gfx_rapi->start_draw_to_framebuffer(fb, noise_scale);
    gfx_rapi->clear_framebuffer(true, true);
    active_fb = framebuffers.find(fb);
}

extern "C" void gfx_copy_framebuffer(int fb_dst, int fb_src, int left, int top, int use_back) {
    const bool is_main_fb = (fb_src == 0);

    if (is_main_fb) {
        if (left > 0 && top > 0) {
            // upscale the position
            left = left * gfx_current_dimensions.width / gfx_current_native_viewport.width;
            top = top * gfx_current_dimensions.height / gfx_current_native_viewport.height;
            // flip Y
            top = gfx_current_dimensions.height - top - 1;
        }
        if (use_back && gfx_msaa_level > 1) {
            // read from the framebuffer we've been rendering to
            fb_src = game_framebuffer;
        }
    }

    gfx_rapi->copy_framebuffer(fb_dst, fb_src, left, top, is_main_fb, (bool)use_back);
}

extern "C" void gfx_reset_framebuffer(void) {
    gfx_rapi->start_draw_to_framebuffer(0, (float)gfx_current_dimensions.height / SCREEN_HEIGHT);
    active_fb = framebuffers.end();
}
