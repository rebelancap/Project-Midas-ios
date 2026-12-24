/* gfx_hdmesh.inl - ours (the Apple port): the handlers of our own opcodes
 * (port_dlops.h), the retained Bean geometry replay and the HD mesh GPU route.
 * Included once by gfx_interp.inl, ahead of gfx_run_dl. */
#if defined(PLATFORM_64BIT)
/* ------------------------------------------------------------------ round 12
 * XBLA step 3 (docs/port-ios/21): the donor's port opcodes, hand-ported from
 * GoldenEye-Decomp-ios engine/port/fast3d/gfx_pc.cpp (55a3a9c8). Only its
 * bean*.c emit them; none is linked before step 4, and GoldenEye's own lists
 * never contain them, so with no Bean file every function here is dead code.
 *
 * A list holding one of them is never retained by the room cache: the cache
 * replays captured triangles under captured state, and none of these is
 * captured (roc_ext_capture_guard). Round 19 retains the Bean rooms another
 * way: G_HDMESH_EXT's fallback (gfx_hdm_*, below gfx_hdmesh) keeps only the
 * fallback's vertices and triangles and reads every one of these states live. */
static inline bool fast3d_ptr_ok(const void* p) { /* donor D146 */
    const uintptr_t v = (uintptr_t)p;
    return v >= 0x10000 && v < 0x0000800000000000ULL;
}

static inline void roc_ext_capture_guard(void) {
    if (roc_capturing != nullptr) {
        roc_capture_bad = true;
        roc_capture_bad_why = "a port EXT opcode (depth bias / tile offset / HD mesh / chr light) in the list";
    }
}

/* G_SETDEPTHBIAS_EXT (donor 523fa05a): Bean rooms' two-faced backs pushed away
 * from the eye. The GL backend adds it to every polygon offset it sets
 * (gfx_opengl set_depth_bias); 0 leaves every GL call exactly as before. */
static void gfx_set_depth_bias(int16_t bias) {
    roc_ext_capture_guard();
    if (bias == rdp.depth_bias) {
        return;
    }
    gfx_flush();
    rdp.depth_bias = bias;
    /* R13-1 (round 12 review): the hoisted gfx_sp_tri1 branch never re-sends
     * the depth mode, so the bias must force a recompute itself. gfx_run_dl
     * already bumps the serial for this non-hot opcode; this keeps any other
     * caller correct too. */
    ge_state_serial++;
    gfx_rapi->set_depth_bias(bias);
    rendering_state.depth_mode = 0xFF; /* the next triangle re-sends the depth mode */
}

/* G_CHRLIGHT_EXT (donor 86cdec2c, round 32c D-300, port/include/chrlight.h):
 * mode 1 saves the lights and the G_LIGHTING bit and loads the HD character's
 * view-space lights; mode 0 restores them. Verbatim but for the capture guard. */
static struct {
    bool pushed;
    bool lighting;
    uint8_t num_lights;
    Light_t lights[MAX_LIGHTS + 1];
} gfx_chr_light_saved;

static void gfx_chr_light(uint32_t mode, uintptr_t w1) {
    roc_ext_capture_guard();
    if (mode == 1) {
        const GfxChrLight* l = (const GfxChrLight*)w1;
        if (gfx_chr_light_saved.pushed || !fast3d_ptr_ok(l) || !l->on || l->numdir < 1 || l->numdir > 2) {
            return;
        }
        gfx_chr_light_saved.pushed = true;
        gfx_chr_light_saved.lighting = (rsp.geometry_mode & G_LIGHTING) != 0;
        gfx_chr_light_saved.num_lights = rsp.current_num_lights;
        memcpy(gfx_chr_light_saved.lights, rsp.current_lights, sizeof(rsp.current_lights));
        for (int i = 0; i < l->numdir; i++) {
            rsp.current_lights[i] = l->dir[i];
        }
        rsp.current_lights[l->numdir] = l->amb;
        rsp.current_num_lights = l->numdir + 1;
        rsp.geometry_mode |= G_LIGHTING;
        rsp.lights_changed = true;
    } else if (gfx_chr_light_saved.pushed) {
        gfx_chr_light_saved.pushed = false;
        memcpy(rsp.current_lights, gfx_chr_light_saved.lights, sizeof(rsp.current_lights));
        rsp.current_num_lights = gfx_chr_light_saved.num_lights;
        if (!gfx_chr_light_saved.lighting) {
            rsp.geometry_mode &= ~G_LIGHTING;
        }
        rsp.lights_changed = true;
    }
}

/* G_HDMESH_EXT (donor 89c9ca07 .. af86a001, Route B D-120): one indexed draw of
 * a built Bean room's static mesh, or - whenever the GPU path cannot reproduce
 * the CPU path's pixels - the same run as G_VTX + G_TRI4 from `fallback`.
 *
 * Midas runs the fallback for every draw (R12-1): the donor's SHADER_OPT_HDMESH
 * vertex shader transcribes the DONOR's gfx_sp_vertex/gfx_sp_tri1, and Midas's
 * per-vertex path is not that one (decal pull, per-pixel fog and far clip
 * varyings, detail LOD fraction, the deferred-XLU sorter's capture, the
 * console-time fill model). A shader that skipped any of them would not draw
 * the fallback's pixels, which is the contract hdmesh.h states. The fallback
 * is what the donor itself draws for lit or WrapFix draws and with
 * GE_HDMESH_CPU=1 (gfx_hdmesh_enabled = 0), so beanstage.c builds it for every
 * draw already. The entry points beanstage.c calls exist with the same
 * signatures; with no GL objects their only job is round 19's: void the
 * retained fallbacks (gfx_hdm_clear). Round 19 (R12-1 b) retains each
 * fallback after its first run (gfx_hdm_fallback). */
extern "C" {
int gfx_hdmesh_enabled = 1;
uint32_t gfx_hdmesh_draws = 0, gfx_hdmesh_fallbacks = 0;
/* round 19: a level build queues its meshes, a freed build releases them -
 * either way the retained fallbacks (gfx_hdm_*) are void from the next frame
 * on (ROC_OP_HDM_CLEAR, applied on the render thread at its frame start) */
/* round 29: and the GPU route's static VBO / IBO are uploaded (queued for the
 * render thread's next frame start) and deleted (ditto) - gfx_hdgpu.h */
void gfx_hdg_queue_upload(struct GfxHdMesh* m);
void gfxHdMeshQueueUpload(struct GfxHdMesh* m) { gfx_roc_queue_op(5 /* ROC_OP_HDM_CLEAR */, 0, NULL); gfx_hdg_queue_upload(m); }
void gfxHdMeshRelease(struct GfxHdMesh* m) { gfx_roc_queue_op(5 /* ROC_OP_HDM_CLEAR */, 0, NULL); gfx_opengl_hdg_release(m); }
}

/* port/apple/extprobe.c (macOS video build only, GE_EXT_PROBE=<variant>) gives
 * the probe display list for this frame; this weak default (every other build,
 * the iOS engine included) gives none. */
extern "C" __attribute__((weak)) const void* geExtProbeList(void) {
    return NULL;
}

/* false: the caller runs the draw's fallback. Round 29 (docs/port-ios/39): the
 * GPU route, defined with the round 19 replay below; off by default except on
 * iOS (Video.XblaMeshGpu / GE_HDMESH_GPU). */
static bool gfx_hdmesh(const GfxHdMeshDraw* d);
#endif /* PLATFORM_64BIT: round 12 port opcodes */

#if defined(PLATFORM_64BIT)
/* ------------------------------------------------------------------ round 19
 * R12-1 (b), docs/port-ios/28: Bean rooms RETAINED. Every G_HDMESH_EXT runs
 * its fallback (a static list of G_VTX + G_TRI4 under the stage / room
 * matrix the Bean list loads just before it). Its first run is recorded: the
 * vertices G_VTX loaded (model position, the unlit colour and texture
 * coordinates the interpreter derived) and each triangle's three vertex ids.
 * Later frames do not walk the list: the recorded vertices go through
 * gfx_vtx_pos (the interpreter's own position / clip / fog code) under the
 * CURRENT matrix, and the triangles through the interpreter's own reject,
 * cull, state hoist and emission (gfx_sp_tri1_v for the first that survives,
 * then gfx_hdm_fast_run: the same source text, gfx_tri_consts.inl /
 * gfx_tri_emit.inl, without the per-triangle re-derivation of state that
 * cannot have changed). Nothing that varies per frame is cached - the tile
 * offset (scroll slots), depth bias, fog, combiner and textures are read live
 * - so the replay draws the interpreter's floats, not an approximation.
 *
 * Stays on the interpreter: a lit draw (G_CHRLIGHT_EXT, G_LIGHTING), a list
 * with anything but G_VTX / G_TRI1 / G_TRI4, a triangle on a slot the list did
 * not load, the room cache capturing or walking, console-time pacing
 * (tickhz=hw: its fill model reads the interpreter's triangles), and the
 * deferred-XLU capture state after the first triangle (the sorter's capacity
 * is per triangle). GE_HDMCACHE=0 turns it off; GE_HDMCACHE_VERIFY=1 runs the
 * interpreter and checks every replayed vertex, triangle and hoisted state
 * against it (counts in the GE_HDMSTATS line).
 *
 * Invalidation: the list pointer is the key, and the words are compared on
 * every use (a reused address with other contents recaptures), as are the
 * vertex segments' bases and the texture scale the vertices were made with.
 * beanstage.c's gfxHdMeshQueueUpload (a level build) and gfxHdMeshRelease (a
 * retired build freed) clear the whole table on the render thread before the
 * next frame that could use a new list (ROC_OP_HDM_CLEAR).
 *
 * Round 19b (R19-10): the Vtx BYTES a list loads are not compared per use.
 * Nothing writes a Bean fallback's Vtx after beanstage.c's build (doc 28
 * "Round 19b": shot-out lights darken the N64 room's own vertices, which a
 * served room does not draw), so a per-use check would pay for nothing. A
 * future writer is still caught: each list keeps a hash of the Vtx bytes it
 * loaded (vsum, over the spans it read); every HDM_AUDIT_PERIOD-th use rehashes
 * them (staggered per list, ~1/64 of the bytes a frame) and a changed list is
 * logged and recaptured, and GE_HDMCACHE_VERIFY=1 rehashes on every use and
 * counts "vtx bytes changed". R19-11: a capture that would take the table past
 * HDM_MAX_BYTES is refused (that list stays on the interpreter), logged once. */
struct HdmVert {
    short ob[3];
    float u, v;
    struct RGBA color;
};
struct HdmSpan {
    const Vtx* p; /* round 19b: a run of Vtx the list's G_VTX words loaded */
    uint32_t n;
};
struct HdmEntry {
    int state = 0; /* 1 retained, 2 interpreter for good */
    uint8_t kind = 0;    /* round 20: 0 a G_HDMESH_EXT fallback (a whole list), 1 a Bean prop / gun list's geometry run */
    uint8_t changes = 0; /* round 20: runs - times its Vtx bytes were found changed (HDM_RUN_MAX_CHANGES) */
    std::vector<Vtx> vcopy; /* round 20: runs - the Vtx bytes it loaded, compared on EVERY use */
    std::vector<Gfx> words;
    uint16_t segmask = 0;
    uintptr_t segbase[16] = {};
    uint16_t tsf_s = 0, tsf_t = 0;
    std::vector<HdmVert> verts;
    std::vector<uint32_t> tris; /* three vertex ids per gfx_sp_tri1 */
    std::vector<std::pair<uint8_t, uint32_t>> last_slots; /* rsp.loaded_vertices as the list leaves them */
    std::vector<HdmSpan> spans; /* round 19b: the Vtx it loaded, in load order */
    uint64_t vsum = 0;          /* ...and their bytes' hash (hdm_vhash) */
    uint32_t audit = 0;         /* uses, for the periodic rehash */
    uint32_t last_frame = 0xffffffffu; /* round 20: runs - the frame (num_dls) of its last replay */
    bool bad = false;
    const char* why = "";
    size_t bytes = 0;
};
static std::unordered_map<const Gfx*, HdmEntry> hdm_map;
static size_t hdm_bytes = 0;
static int32_t hdm_slot_vid[MAX_VERTICES + 4];
static uint32_t hdm_ver_vi, hdm_ver_ti;
static std::vector<struct LoadedVertex> hdm_hv;
static uint32_t hdm_stat_replays, hdm_stat_captures, hdm_stat_refused, hdm_stat_interp, hdm_stat_recapture,
    hdm_stat_tris, hdm_stat_fast, hdm_stat_full, hdm_stat_verts, hdm_stat_clears, hdm_stat_notready;
static uint32_t hdm_ver_lists, hdm_ver_vmis, hdm_ver_tmis, hdm_ver_vtx, hdm_ver_tri;
static uint32_t hdm_stat_audits, hdm_stat_changed, hdm_ver_bmis, hdm_stat_capseq; /* round 19b */
static uint32_t hdm_stat_runs, hdm_stat_run_tris, hdm_stat_run_caps, hdm_stat_run_interp, hdm_stat_run_lit,
    hdm_stat_vcmp, hdm_stat_run_again, hdm_stat_dl_prop, hdm_stat_dl_gun, hdm_stat_dl_chr; /* round 20: Bean prop / gun runs */
static uint64_t hdm_ver_vsum;
#define HDM_MAX_BYTES (96u * 1024u * 1024u)
#define HDM_MAX_WORDS (1u << 20)
#define HDM_AUDIT_PERIOD 64u /* round 19b: a power of two */

/* round 19b: one Vtx's 16 bytes folded into a list's hash (load order) */
static inline uint64_t hdm_vhash(uint64_t h, const Vtx* v) {
    uint64_t a, b;
    memcpy(&a, v, 8);
    memcpy(&b, (const uint8_t*)v + 8, 8);
    h = (h ^ a) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
    h = (h ^ b) * 0xBF58476D1CE4E5B9ull;
    h ^= h >> 32;
    return h;
}

static uint64_t hdm_vsum_now(const HdmEntry& en) {
    uint64_t h = 0;
    for (const HdmSpan& s : en.spans) {
        for (uint32_t i = 0; i < s.n; i++) {
            h = hdm_vhash(h, s.p + i);
        }
    }
    return h;
}

/* the periodic rehash: true = the bytes differ from the capture's */
static bool hdm_audit_changed(const HdmEntry& en) {
    hdm_stat_audits++;
    return hdm_vsum_now(en) != en.vsum;
}

static int hdm_mode(void) { /* 0 off, 1 on, 2 verify */
    static int m = -1;
    if (m < 0) {
        const char* e = getenv("GE_HDMCACHE");
        const char* v = getenv("GE_HDMCACHE_VERIFY");
        m = (e != NULL && e[0] == '0') ? 0 : ((v != NULL && v[0] == '1') ? 2 : 1);
    }
    return m;
}

extern "C" void gfx_hdm_clear(void) {
    if (!hdm_map.empty()) {
        hdm_stat_clears++;
    }
    hdm_map.clear();
    hdm_bytes = 0;
}

static void hdm_cap_vertex(size_t slot, const Vtx* src, const struct LoadedVertex* d) {
    HdmEntry& en = *hdm_cap;
    const short* ob = src->v.ob;
    if (slot >= MAX_VERTICES) {
        en.bad = true;
        en.why = "vertex slot out of range";
        return;
    }
    if (hdm_verifying) {
        hdm_ver_vsum = hdm_vhash(hdm_ver_vsum, src);
        const uint32_t vi = hdm_ver_vi++;
        if (vi >= hdm_hv.size()) {
            hdm_ver_vmis++;
            return;
        }
        const struct LoadedVertex& r = hdm_hv[vi];
        hdm_ver_vtx++;
        if (memcmp(&r.x, &d->x, sizeof(float) * 6) != 0 || memcmp(&r.color, &d->color, sizeof(r.color)) != 0
            || r.fog != d->fog || r.clip_rej != d->clip_rej) {
            hdm_ver_vmis++;
        }
        hdm_slot_vid[slot] = (int32_t)vi;
        return;
    }
    if (!en.spans.empty() && en.spans.back().p + en.spans.back().n == src) {
        en.spans.back().n++;
    } else {
        en.spans.push_back(HdmSpan{ src, 1u });
    }
    en.vsum = hdm_vhash(en.vsum, src);
    if (en.kind == 1) {
        en.vcopy.push_back(*src); /* round 20: a run's exact per-use check */
    }
    HdmVert hv;
    hv.ob[0] = ob[0];
    hv.ob[1] = ob[1];
    hv.ob[2] = ob[2];
    hv.u = d->u;
    hv.v = d->v;
    hv.color = d->color;
    hdm_slot_vid[slot] = (int32_t)en.verts.size();
    en.verts.push_back(hv);
}

static void hdm_cap_tri(uint8_t a, uint8_t b, uint8_t c, bool is_rect) {
    HdmEntry& en = *hdm_cap;
    if (is_rect || a >= MAX_VERTICES || b >= MAX_VERTICES || c >= MAX_VERTICES || hdm_slot_vid[a] < 0
        || hdm_slot_vid[b] < 0 || hdm_slot_vid[c] < 0) {
        en.bad = true;
        en.why = "a triangle on a slot the list did not load";
        return;
    }
    if (hdm_verifying) {
        const uint32_t ti = hdm_ver_ti++;
        hdm_ver_tri++;
        if ((size_t)ti * 3 + 2 >= en.tris.size() || en.tris[ti * 3] != (uint32_t)hdm_slot_vid[a]
            || en.tris[ti * 3 + 1] != (uint32_t)hdm_slot_vid[b] || en.tris[ti * 3 + 2] != (uint32_t)hdm_slot_vid[c]) {
            hdm_ver_tmis++;
        }
        return;
    }
    en.tris.push_back((uint32_t)hdm_slot_vid[a]);
    en.tris.push_back((uint32_t)hdm_slot_vid[b]);
    en.tris.push_back((uint32_t)hdm_slot_vid[c]);
}

/* the list's words through its G_ENDDL; false = not a pure geometry run */
static bool hdm_scan(const Gfx* dl, HdmEntry& en) {
    for (uint32_t i = 0; i < HDM_MAX_WORDS; i++) {
        const Gfx& g = dl[i];
        const uint8_t op = (uint8_t)(g.words.w0 >> 24);
        en.words.push_back(g);
        if (op == (uint8_t)G_ENDDL) {
            return true;
        }
        if (op == (uint8_t)G_VTX) {
            const uintptr_t w1 = g.words.w1;
            if (w1 < (uintptr_t)0x10000000u) {
                const unsigned seg = (unsigned)(w1 >> 24) & 15u; /* both GBI forms name the slot here */
                en.segmask |= (uint16_t)(1u << seg);
                en.segbase[seg] = segmentPointers[seg];
            }
        } else if (op != (uint8_t)G_TRI1 && op != (uint8_t)G_TRI4) {
            en.why = "a command other than G_VTX / G_TRI";
            return false;
        }
    }
    en.why = "no G_ENDDL";
    return false;
}

static inline bool hdm_list_same(const Gfx* dl, const HdmEntry& en) {
    /* word by word, stopping at the first difference: a shorter list now at
     * this address ends (G_ENDDL) where the recording does not, so nothing
     * past the live list's end is read */
    const Gfx* r = en.words.data();
    const size_t n = en.words.size();
    for (size_t i = 0; i < n; i++) {
        if (dl[i].words.w0 != r[i].words.w0 || dl[i].words.w1 != r[i].words.w1) {
            return false;
        }
    }
    for (unsigned seg = 0; seg < 16; seg++) {
        if ((en.segmask & (1u << seg)) && segmentPointers[seg] != en.segbase[seg]) {
            return false;
        }
    }
    return true;
}

/* the rest of the run after a full-path triangle left ge_ts valid for this
 * state: gfx_sp_tri1_v's reject, cull and emission, the hoist and the
 * per-draw constants taken once (nothing between two G_TRI words of a
 * geometry-only list can change them) */
static uint32_t gfx_hdm_fast_run(const uint32_t* tris, uint32_t k, uint32_t nt, struct LoadedVertex* hv) {
    /* the hoist, by the names the shared text uses */
    const bool (&used_textures)[2] = ge_ts.used_textures;
    const bool use_alpha = ge_ts.use_alpha, use_fog = ge_ts.use_fog, use_pixfog = ge_ts.use_pixfog;
    const bool use_grayscale = ge_ts.use_grayscale;
    ColorCombiner* const comb = ge_ts.comb;
    const uint8_t num_inputs = ge_ts.num_inputs;
    const struct GfxClipParameters clip_parameters = ge_ts.clip_parameters;
    const bool dec_pull = ge_ts.dec_pull;
    const float dec_pull_b = ge_ts.dec_pull_b;
    const float (&tc_su)[2] = ge_ts.tc_su, (&tc_sv)[2] = ge_ts.tc_sv, (&tc_bu)[2] = ge_ts.tc_bu, (&tc_bv)[2] = ge_ts.tc_bv;
    const float (&tc_p)[2] = ge_ts.tc_p, (&tc_c)[2] = ge_ts.tc_c, (&tc_iw)[2] = ge_ts.tc_iw, (&tc_ih)[2] = ge_ts.tc_ih;
    const float (&tc_cs)[2] = ge_ts.tc_cs, (&tc_ct)[2] = ge_ts.tc_ct;
    const bool (&tc_clamps)[2] = ge_ts.tc_clamps, (&tc_clampt)[2] = ge_ts.tc_clampt;
#include "gfx_tri_consts.inl"
    const bool noclip = (rsp.extra_geometry_mode & G_NO_CLIPPING_EXT) != 0;
    const uint32_t cull = rsp.geometry_mode & G_CULL_BOTH;
    for (; k < nt; k++) {
        struct LoadedVertex* v1 = &hv[tris[k * 3]];
        struct LoadedVertex* v2 = &hv[tris[k * 3 + 1]];
        struct LoadedVertex* v3 = &hv[tris[k * 3 + 2]];
        ge_flush_origin = ge_tri_origin & 15u;
        roc_stat_tri_origin[ge_flush_origin]++;
        ge_tris_submitted++;
        if (!noclip && gfx_tri_rejected(v1, v2, v3)) {
            ge_tris_cliprej++;
            continue;
        }
        if (cull != 0) {
            const float cross = gfx_tri_cross(v1, v2, v3);
            const bool culled = cull == G_CULL_FRONT ? cross <= 0 : (cull == G_CULL_BACK ? cross >= 0 : true);
            if (culled) {
                ge_tris_culled++;
                continue;
            }
        }
        ge_tris_drawn++;
        if (v1->w > 0.0f && v2->w > 0.0f && v3->w > 0.0f) {
            g_PortHwLoad.tris++; /* the cheap half of the fill block (no fill is wanted here: hdm_hw_pace) */
        }
        struct LoadedVertex* v_arr[3] = { v1, v2, v3 };
        const uint32_t roc_vstart = buf_vbo_len;
        int roc_fog_ofs = -1, roc_pixfog_ofs = -1;
#include "gfx_tri_emit.inl"
        (void)roc_fog_ofs;
        (void)roc_pixfog_ofs;
        hdm_stat_fast++;
        gfx_buf_tri_done(); /* flushes by capacity, and a decal batch at 256 (upstream 1.1.0) */
    }
    return k;
}

/* ge_ts describes the state the next triangle would be drawn with, and that
 * triangle would not go to the deferred-XLU sorter - nor (1.1.0) need any
 * other per-triangle step of upstream 1.1.0's gfx_sp_tri1_v: a direct cut-out's
 * batch regime, the X-ray's state swap (GeXrayTri) or a GE_ORTHOWALLS fold */
static inline bool gfx_hdm_fast_ready(void) {
    /* round 20: a texture slot's change flag counts only when the hoisted
     * combiner samples that slot. gfx_sp_tri1_v imports (and clears) slot i
     * only if comb->used_textures[i]; a one-texture draw after a load leaves
     * slot 1's flag set, and every other input of the hoist is covered by
     * ge_state_serial (tile and load commands bump it), so its recompute
     * would re-derive the same state. */
    if (gfx_tri_hoist == 0 || ge_ts.prg == NULL || ge_ts.serial != ge_state_serial || ge_ts.fp != gfx_tri_fp(false)
        || (rdp.textures_changed[0] && ge_ts.comb->used_textures[0])
        || (rdp.textures_changed[1] && ge_ts.comb->used_textures[1]) || rdp.viewport_or_scissor_changed) {
        return false;
    }
    if (s_XrayOn || ge_direct_on || ge_ortho_on == 1) {
        return false;
    }
    return !gfx_tri_state_is_xlu(ge_ts);
}

static void gfx_run_dl(Gfx* cmd);

/* the vertices under the current matrix: gfx_sp_vertex's position half on
 * the recorded loads */
static void hdm_transform(const HdmEntry& en) {
    const size_t nv = en.verts.size();
    if (hdm_hv.size() < nv) {
        hdm_hv.resize(nv);
    }
    struct LoadedVertex* hv = hdm_hv.data();
    const HdmVert* src = en.verts.data();
    GeVtxXform X;
    gfx_vtx_xform_init(&X);
    for (size_t i = 0; i < nv; i++) {
        struct LoadedVertex* d = &hv[i];
        gfx_vtx_pos(d, src[i].ob, X);
        d->u = src[i].u;
        d->v = src[i].v;
        d->color = src[i].color;
    }
    hdm_stat_verts += (uint32_t)nv;
}

static void gfx_hdm_replay(const HdmEntry& en) {
    hdm_transform(en);
    struct LoadedVertex* hv = hdm_hv.data();
    const uint32_t* tris = en.tris.data();
    const uint32_t nt = (uint32_t)(en.tris.size() / 3);
    const bool noclip = (rsp.extra_geometry_mode & G_NO_CLIPPING_EXT) != 0;
    const uint32_t cull = rsp.geometry_mode & G_CULL_BOTH;
    uint32_t k = 0;
    while (k < nt) {
        struct LoadedVertex* v1 = &hv[tris[k * 3]];
        struct LoadedVertex* v2 = &hv[tris[k * 3 + 1]];
        struct LoadedVertex* v3 = &hv[tris[k * 3 + 2]];
        k++;
        /* gfx_sp_tri1_v's own first steps for a triangle it would drop
         * (counters included); the GE_GFX_STATS sample dump is not repeated */
        if (!noclip && gfx_tri_rejected(v1, v2, v3)) {
            ge_flush_origin = ge_tri_origin & 15u;
            roc_stat_tri_origin[ge_flush_origin]++;
            ge_tris_submitted++;
            ge_tris_cliprej++;
            continue;
        }
        if (cull != 0) {
            const float cross = gfx_tri_cross(v1, v2, v3);
            if (cull == G_CULL_FRONT ? cross <= 0 : (cull == G_CULL_BACK ? cross >= 0 : true)) {
                ge_flush_origin = ge_tri_origin & 15u;
                roc_stat_tri_origin[ge_flush_origin]++;
                ge_tris_submitted++;
                ge_tris_culled++;
                continue;
            }
        }
        gfx_sp_tri1_v(v1, v2, v3, false);
        hdm_stat_full++;
        if (k < nt && gfx_hdm_fast_ready()) {
            k = gfx_hdm_fast_run(tris, k, nt, hv);
        } else if (k < nt) {
            hdm_stat_notready++;
        }
    }
    for (const auto& s : en.last_slots) {
        rsp.loaded_vertices[s.first] = hv[s.second];
    }
    hdm_stat_tris += nt;
    hdm_stat_replays++;
}

/* console-time pacing (tickhz=hw) and GE_HWCAL read the interpreter's triangles
 * (the fill estimate of gfx_sp_tri1_v): no replay */
static bool hdm_hw_pace(void) {
    return ge_hw_fill_wanted; /* latched by gfx_run */
}

static void hdm_erase(std::unordered_map<const Gfx*, HdmEntry>::iterator it) {
    hdm_bytes -= it->second.bytes < hdm_bytes ? it->second.bytes : hdm_bytes;
    hdm_map.erase(it);
}

static void hdm_drop_vectors(HdmEntry& en) {
    std::vector<Gfx>().swap(en.words);
    std::vector<HdmVert>().swap(en.verts);
    std::vector<uint32_t>().swap(en.tris);
    std::vector<HdmSpan>().swap(en.spans);
    std::vector<Vtx>().swap(en.vcopy);
    std::vector<std::pair<uint8_t, uint32_t>>().swap(en.last_slots);
}

/* the first run has just been recorded into en (hdm_cap): keep it, or leave
 * the list on the interpreter (state 2) - a bad or empty recording, or one
 * that would take the table past HDM_MAX_BYTES (R19-11) */
static void hdm_finish_capture(const Gfx* dl, HdmEntry& en) {
    if (en.bad || en.tris.empty()) {
        static int logged = 0;
        if (en.bad && logged < 8) {
            logged++;
            fprintf(stderr, "ge: hdmcache: %s %p stays on the interpreter (%s)\n", en.kind == 1 ? "run" : "list",
                    (const void*)dl, en.why);
        }
        en.state = 2;
        hdm_drop_vectors(en);
        hdm_stat_refused++;
        return;
    }
    for (int i = 0; i < MAX_VERTICES; i++) {
        if (hdm_slot_vid[i] >= 0) {
            en.last_slots.push_back(std::make_pair((uint8_t)i, (uint32_t)hdm_slot_vid[i]));
        }
    }
    en.words.shrink_to_fit();
    en.verts.shrink_to_fit();
    en.tris.shrink_to_fit();
    en.spans.shrink_to_fit();
    en.vcopy.shrink_to_fit();
    en.bytes = en.words.size() * sizeof(Gfx) + en.verts.size() * sizeof(HdmVert) + en.tris.size() * sizeof(uint32_t)
        + en.last_slots.size() * sizeof(en.last_slots[0]) + en.spans.size() * sizeof(HdmSpan)
        + en.vcopy.size() * sizeof(Vtx) + sizeof(HdmEntry);
    if (hdm_bytes + en.bytes > HDM_MAX_BYTES) {
        /* R19-11: this one would take the table past its cap - it stays on
         * the interpreter (until the next clear) */
        static int logged = 0;
        if (!logged) {
            logged = 1;
            fprintf(stderr, "ge: hdmcache: table full (%.1f MB + %.1f MB > %u MB): list %p stays on the interpreter "
                            "(so does any later list that does not fit; logged once)\n", hdm_bytes / 1048576.0, en.bytes / 1048576.0,
                    HDM_MAX_BYTES / (1024u * 1024u), (const void*)dl);
        }
        en.state = 2;
        en.bytes = 0;
        hdm_drop_vectors(en);
        hdm_stat_refused++;
        return;
    }
    hdm_bytes += en.bytes;
    en.audit = hdm_stat_capseq++; /* staggers the lists' rehash uses */
    en.state = 1;
    hdm_stat_captures++;
    if (en.kind == 1) {
        hdm_stat_run_caps++;
    }
}

/* GE_HDMCACHE_VERIFY=1: the interpreter draws `words`; every vertex,
 * triangle and hoisted state is checked against what the replay would use */
static void hdm_verify_use(HdmEntry& en, Gfx* words) {
    hdm_transform(en);
    for (int i = 0; i < MAX_VERTICES + 4; i++) hdm_slot_vid[i] = -1;
    hdm_ver_vi = hdm_ver_ti = 0;
    hdm_ver_vsum = 0;
    hdm_verifying = true;
    hdm_cap = &en;
    gfx_run_dl(words);
    hdm_cap = nullptr;
    hdm_verifying = false;
    if (hdm_ver_vi != en.verts.size() || (size_t)hdm_ver_ti * 3 != en.tris.size()) {
        hdm_ver_tmis++;
    }
    if (hdm_ver_vsum != en.vsum) { /* R19-10: the Vtx bytes changed since the capture */
        hdm_ver_bmis++;
    }
    hdm_ver_lists++;
}

/* G_HDMESH_EXT's fallback: replayed, recorded, or interpreted */
static void gfx_hdm_fallback(const Gfx* dl) {
    const int mode = hdm_mode();
    if (mode == 0 || hdm_hw_pace() || roc_capturing != nullptr || roc_walk != nullptr || hdm_cap != nullptr
        || (rsp.geometry_mode & G_LIGHTING) != 0 || (uint8_t)(dl[0].words.w0 >> 24) == (uint8_t)G_ENDDL) {
        hdm_stat_interp++;
        gfx_run_dl((Gfx*)dl);
        return;
    }
    auto it = hdm_map.find(dl);
    if (it != hdm_map.end() && it->second.kind != 0) {
        hdm_erase(it); /* round 20: a run recorded at this address once (freed memory reused) */
        it = hdm_map.end();
    }
    if (it != hdm_map.end() && it->second.state == 1) {
        HdmEntry& en = it->second;
        if (!hdm_list_same(dl, en)) {
            hdm_erase(it); /* another list at this address: recapture below */
            hdm_stat_recapture++;
            it = hdm_map.end();
        } else if (en.tsf_s != rsp.texture_scaling_factor.s || en.tsf_t != rsp.texture_scaling_factor.t) {
            hdm_stat_interp++;
            gfx_run_dl((Gfx*)dl);
            return;
        } else if (mode == 2) {
            hdm_verify_use(en, (Gfx*)dl);
            return;
        } else if ((++en.audit & (HDM_AUDIT_PERIOD - 1u)) == 0u && hdm_audit_changed(en)) {
            /* R19-10 guard: a writer changed the Vtx this list loads (none
             * exists, doc 28 "Round 19b") - recapture it, from this use on */
            static int logged = 0;
            hdm_stat_changed++;
            if (logged < 8) {
                logged++;
                fprintf(stderr, "ge: hdmcache: list %p: its Vtx bytes changed since the capture - recaptured "
                                "(a runtime Vtx writer exists: R19-10, docs/port-ios/28)\n", (const void*)dl);
            }
            hdm_erase(it);
            hdm_stat_recapture++;
            it = hdm_map.end();
        } else {
            gfx_hdm_replay(en);
            return;
        }
    }
    if (it != hdm_map.end() || hdm_bytes >= HDM_MAX_BYTES) { /* refused, or the table is full */
        hdm_stat_interp++;
        gfx_run_dl((Gfx*)dl);
        return;
    }
    HdmEntry& en = hdm_map[dl];
    if (!hdm_scan(dl, en)) {
        en.state = 2;
        std::vector<Gfx>().swap(en.words);
        hdm_stat_refused++;
        hdm_stat_interp++;
        gfx_run_dl((Gfx*)dl);
        return;
    }
    en.tsf_s = rsp.texture_scaling_factor.s;
    en.tsf_t = rsp.texture_scaling_factor.t;
    for (int i = 0; i < MAX_VERTICES + 4; i++) hdm_slot_vid[i] = -1;
    hdm_cap = &en;
    gfx_run_dl((Gfx*)dl);
    hdm_cap = nullptr;
    hdm_finish_capture(dl, en);
}

/* ------------------------------------------------------------------ round 20
 * R19-5, docs/port-ios/29: Bean PROP and GUN lists retained too. beanmodel.c
 * (writeList) writes each node of an HD prop or first-person gun as a static
 * host list: a fixed prologue, then per picture a texture load followed by a
 * run of 16-vertex G_VTX + G_TRI4 batches through SPSEGMENT_MODEL_VTX, the
 * node's host Vtx array that model.c's modelRenderNodeBean points the segment
 * at, after loading the node's own matrix (G_MTX) - every frame, once per
 * instance. Neither the list nor its Vtx is written after the build.
 *
 * Unlike a room fallback, such a list mixes state with geometry, so the unit
 * retained here is a GEOMETRY RUN: the maximal G_VTX / G_TRI1 / G_TRI4 words
 * starting at a G_VTX of the list, keyed by that word's address. The state
 * words between runs (texture loads, G_TEXTURE, geometry modes) are
 * interpreted as always; a run is recorded on its first use (the interpreter
 * draws a copy of its words with a G_ENDDL appended, hdm_cap records) and
 * replayed after that by gfx_hdm_replay - the same code as a room's, under
 * the matrix the list's caller just loaded. The data is per list, the matrix
 * and every other state live, so one list drawn by N instances a frame is N
 * replays of one entry.
 *
 * Which lists: the G_DL handler names the list being run (hdm_runs_list) only
 * when it is a host list (not in the guest window) that opens with
 * beanmodel.c's prologue and is not beanchr.c's (whose seventh word is
 * G_CHRLIGHT_EXT: characters stay on the interpreter, lit or not). Nothing
 * else - N64 lists, rooms, the XBLA-off path - can reach a run.
 *
 * Per use, a run is replayed only if: its words are the recorded ones and the
 * run still ends where it did; the vertex segment bases and the texture scale
 * are the recorded ones; G_LIGHTING is off (a sphere-mapped picture's texgen
 * run stays on the interpreter); and its Vtx BYTES equal the recorded copy
 * (memcmp of the spans it loaded, every use - not the rooms' 1-in-64 hash,
 * because a prop list is a few hundred bytes of Vtx and the check is exact).
 * A run whose bytes keep changing (HDM_RUN_MAX_CHANGES) stays on the
 * interpreter until the next clear. Translucent triangles take the full path
 * (the deferred-XLU sorter), on the replayed vertices, as in a room. The runs
 * share the rooms' table, cap, clear, verify mode and stats. */
static const Gfx* hdm_runs_list = nullptr; /* the Bean prop / gun list gfx_run_dl is running, or nullptr */
#define HDM_RUN_MAX_CHANGES 4u

static bool hdm_bean_model_list(const Gfx* g) {
    if (hdm_mode() == 0 || !fast3d_ptr_ok(g) || GUEST_IN_WINDOW(g)) {
        return false;
    }
    /* beanmodel.c writeList: PIPESYNC, texture LOD, TEXTDETAIL clamp, bilinear */
    if (g[0].words.w0 != 0xe7000000u || g[0].words.w1 != 0u || g[1].words.w0 != 0xba001001u
        || g[1].words.w1 != 0x00010000u || g[2].words.w0 != 0xba001102u || g[2].words.w1 != 0u
        || g[3].words.w0 != 0xba000c02u || g[3].words.w1 != 0x00002000u || g[4].words.w0 != 0xb6000000u) {
        return false;
    }
    if (g[4].words.w1 == 0x00003000u) {
        hdm_stat_dl_prop++;
        return true; /* a prop: both faces */
    }
    /* the watch arm / gun form (G_CULL_BACK), unless it is beanchr.c's
     * character list, whose next word is its G_CHRLIGHT_EXT push */
    if (g[4].words.w1 != 0x00001000u || g[5].words.w0 != 0xb7000000u || g[5].words.w1 != 0x00002000u) {
        return false;
    }
    if ((uint8_t)(g[6].words.w0 >> 24) == (uint8_t)G_CHRLIGHT_EXT) {
        hdm_stat_dl_chr++;
        return false;
    }
    hdm_stat_dl_gun++;
    return true;
}

static inline bool hdm_geom_op(uint8_t op) {
    return op == (uint8_t)G_VTX || op == (uint8_t)G_TRI1 || op == (uint8_t)G_TRI4;
}

/* the run's words (and a G_ENDDL, so the interpreter can draw the copy) */
static bool hdm_scan_run(const Gfx* cmd, HdmEntry& en) {
    uint32_t i = 0;
    for (; i < HDM_MAX_WORDS; i++) {
        const Gfx& g = cmd[i];
        const uint8_t op = (uint8_t)(g.words.w0 >> 24);
        if (!hdm_geom_op(op)) {
            break;
        }
        if (op == (uint8_t)G_VTX) {
            const uintptr_t w1 = g.words.w1;
            if (w1 < (uintptr_t)0x10000000u) {
                const unsigned seg = (unsigned)(w1 >> 24) & 15u;
                en.segmask |= (uint16_t)(1u << seg);
                en.segbase[seg] = segmentPointers[seg];
            }
        }
        en.words.push_back(g);
    }
    if (i == HDM_MAX_WORDS) {
        en.why = "run too long";
        return false;
    }
    Gfx end;
    memset(&end, 0, sizeof(end));
    end.words.w0 = (uintptr_t)(uint8_t)G_ENDDL << 24;
    en.words.push_back(end);
    return true;
}

/* the live run is the recorded one: the same words, ending at the same place,
 * through the same segment bases */
static inline bool hdm_run_same(const Gfx* cmd, const HdmEntry& en) {
    const Gfx* r = en.words.data();
    const size_t n = en.words.size() - 1; /* the recorded G_ENDDL is ours */
    for (size_t i = 0; i < n; i++) {
        if (cmd[i].words.w0 != r[i].words.w0 || cmd[i].words.w1 != r[i].words.w1) {
            return false;
        }
    }
    /* every word before n is G_VTX / G_TRI, so the live list has a word n */
    if (hdm_geom_op((uint8_t)(cmd[n].words.w0 >> 24))) {
        return false;
    }
    for (unsigned seg = 0; seg < 16; seg++) {
        if ((en.segmask & (1u << seg)) && segmentPointers[seg] != en.segbase[seg]) {
            return false;
        }
    }
    return true;
}

/* the Vtx bytes the run loads are the recorded ones (exact; the spans are
 * live: the run's words and segment bases were just found unchanged) */
static inline bool hdm_run_bytes_same(const HdmEntry& en) {
    const Vtx* c = en.vcopy.data();
    for (const HdmSpan& sp : en.spans) {
        if (memcmp(sp.p, c, sizeof(Vtx) * sp.n) != 0) {
            return false;
        }
        c += sp.n;
    }
    hdm_stat_vcmp += (uint32_t)en.vcopy.size();
    return true;
}

/* gfx_run_dl's G_VTX inside hdm_runs_list: the geometry run starting at cmd.
 * Returns its last word when the run was drawn here (replayed, recorded or
 * verified), nullptr when the caller interprets cmd as usual. */
static Gfx* gfx_hdm_run(Gfx* cmd) {
    const int mode = hdm_mode();
    if (mode == 0 || hdm_hw_pace() || roc_capturing != nullptr || roc_walk != nullptr || hdm_cap != nullptr) {
        hdm_stat_run_interp++;
        return nullptr;
    }
    if ((rsp.geometry_mode & G_LIGHTING) != 0) {
        hdm_stat_run_lit++; /* texgen (sphere-mapped picture): the interpreter */
        return nullptr;
    }
    auto it = hdm_map.find(cmd);
    if (it != hdm_map.end() && it->second.kind != 1) {
        hdm_erase(it); /* a room fallback recorded at this address once (freed memory reused) */
        it = hdm_map.end();
    }
    uint8_t changes = 0;
    if (it != hdm_map.end()) {
        HdmEntry& en = it->second;
        if (en.state != 1) {
            hdm_stat_run_interp++;
            return nullptr;
        }
        if (!hdm_run_same(cmd, en)) {
            hdm_erase(it); /* another run at this address: recapture below */
            hdm_stat_recapture++;
            it = hdm_map.end();
        } else if (en.tsf_s != rsp.texture_scaling_factor.s || en.tsf_t != rsp.texture_scaling_factor.t) {
            hdm_stat_run_interp++;
            return nullptr;
        } else if (!hdm_run_bytes_same(en)) {
            /* a writer changed the Vtx this run loads: recapture it, or after
             * HDM_RUN_MAX_CHANGES leave it on the interpreter */
            static int logged = 0;
            hdm_stat_changed++;
            if (logged < 8) {
                logged++;
                fprintf(stderr, "ge: hdmcache: run %p: its Vtx bytes changed since the capture - %s\n", (const void*)cmd,
                        en.changes + 1u >= HDM_RUN_MAX_CHANGES ? "left on the interpreter" : "recaptured");
            }
            changes = (uint8_t)(en.changes + 1u);
            if (changes >= HDM_RUN_MAX_CHANGES) {
                hdm_bytes -= en.bytes < hdm_bytes ? en.bytes : hdm_bytes;
                en.bytes = 0;
                en.state = 2;
                en.changes = changes;
                hdm_drop_vectors(en);
                hdm_stat_run_interp++;
                return nullptr;
            }
            hdm_erase(it);
            hdm_stat_recapture++;
            it = hdm_map.end();
        } else {
            const size_t n = en.words.size() - 1;
            if (mode == 2) {
                const Gfx* saved = hdm_runs_list;
                hdm_runs_list = nullptr;
                hdm_verify_use(en, en.words.data());
                hdm_runs_list = saved;
            } else {
                gfx_hdm_replay(en);
                hdm_stat_runs++;
                hdm_stat_run_again += en.last_frame == num_dls; /* another instance of the same list this frame */
                en.last_frame = num_dls;
                hdm_stat_run_tris += (uint32_t)(en.tris.size() / 3);
            }
            return cmd + n - 1;
        }
    }
    if (hdm_bytes >= HDM_MAX_BYTES) {
        hdm_stat_run_interp++;
        return nullptr;
    }
    HdmEntry& en = hdm_map[cmd];
    en.kind = 1;
    en.changes = changes;
    if (!hdm_scan_run(cmd, en)) {
        en.state = 2;
        std::vector<Gfx>().swap(en.words);
        hdm_stat_refused++;
        hdm_stat_run_interp++;
        return nullptr;
    }
    const size_t n = en.words.size() - 1;
    en.tsf_s = rsp.texture_scaling_factor.s;
    en.tsf_t = rsp.texture_scaling_factor.t;
    for (int i = 0; i < MAX_VERTICES + 4; i++) hdm_slot_vid[i] = -1;
    const Gfx* saved = hdm_runs_list;
    hdm_runs_list = nullptr;
    hdm_cap = &en;
    gfx_run_dl(en.words.data()); /* the interpreter draws the run (its words, then our G_ENDDL) */
    hdm_cap = nullptr;
    hdm_runs_list = saved;
    hdm_finish_capture(cmd, en); /* may leave it on the interpreter (state 2): it is drawn either way */
    return cmd + n - 1;
}

/* ------------------------------------------------------------------ round 21
 * docs/port-ios/30: shot-out lights in the HD rooms. G_VTXPATCH_EXT (w1 = a
 * host block of uintptr_t: [0] = n, then n pairs {Vtx *dst, rgba}, rgba =
 * cn[0] | cn[1] << 8 | cn[2] << 16 | cn[3] << 24; written by beanstage.c
 * darkPatchEmit()) recolours Bean room Vtx in place, in stream order: the
 * command is the first word of the frame's first Bean list, so every Bean
 * draw of this frame and none of an earlier one sees the new colours. This
 * is the only writer of those Vtx after the build, and it runs on the thread
 * that reads them (the render thread, or the one thread in synchronous mode).
 *
 * The retained fallbacks (round 19/20) recorded colours: every entry that
 * loaded a patched Vtx is erased here, before any use this frame, so it is
 * recaptured from the new bytes on its next use - exact, not the 1-in-64
 * audit's catch. Counted in the GE_HDMSTATS line ("patched"). */
static uint32_t hdm_stat_patches, hdm_stat_patched_vtx, hdm_stat_patch_voided;
static void gfx_vtx_patch(const uintptr_t* blk) {
    const uintptr_t n = blk[0];
    std::vector<uintptr_t> at;
    at.reserve((size_t)n);
    for (uintptr_t i = 0; i < n; i++) {
        Vtx* v = (Vtx*)blk[1 + i * 2];
        const uint32_t c = (uint32_t)blk[2 + i * 2];
        if (v == nullptr || !fast3d_ptr_ok(v)) {
            continue;
        }
        v->v.cn[0] = (uint8_t)c;
        v->v.cn[1] = (uint8_t)(c >> 8);
        v->v.cn[2] = (uint8_t)(c >> 16);
        v->v.cn[3] = (uint8_t)(c >> 24);
        gfx_opengl_hdg_patch(v, c); /* round 29: the uploaded copy of a GPU-route mesh, if one holds it */
        at.push_back((uintptr_t)v);
    }
    std::sort(at.begin(), at.end());
    uint32_t voided = 0;
    for (auto it = hdm_map.begin(); it != hdm_map.end();) {
        bool hit = false;
        for (const HdmSpan& sp : it->second.spans) {
            const uintptr_t lo = (uintptr_t)sp.p, hi = (uintptr_t)(sp.p + sp.n);
            auto f = std::lower_bound(at.begin(), at.end(), lo);
            if (f != at.end() && *f < hi) {
                hit = true;
                break;
            }
        }
        if (hit) {
            hdm_bytes -= it->second.bytes < hdm_bytes ? it->second.bytes : hdm_bytes;
            it = hdm_map.erase(it);
            voided++;
        } else {
            ++it;
        }
    }
    hdm_stat_patches++;
    hdm_stat_patched_vtx += (uint32_t)at.size();
    hdm_stat_patch_voided += voided;
    static int logged = 0;
    static int patchlog = -1; /* round 28 (doc 38 item 7): read once, not per patch */
    if (patchlog < 0) patchlog = (getenv("GE_HDMSTATS") != NULL || getenv("GE_LIGHTDBG") != NULL);
    if (logged < 16 && patchlog) {
        logged++;
        fprintf(stderr, "ge: vtxpatch: frame %u: %zu Bean Vtx recoloured, %u retained lists voided\n", num_dls, at.size(),
                voided);
    }
}

static void hdg_stats_print(void); /* round 29, below */
/* GE_HDMSTATS=1: a line every 300 frames */
static void gfx_hdm_frame_stats(void) {
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("GE_HDMSTATS");
        on = (e != NULL && e[0] != '0') ? 1 : 0;
    }
    if (!on || (num_dls % 300u) != 0u) {
        return;
    }
    size_t nruns = 0;
    for (const auto& kv : hdm_map) {
        nruns += kv.second.kind == 1 && kv.second.state == 1;
    }
    fprintf(stderr, "ge: hdmcache: %zu lists %.1f MB | per 300 frames: replays %u (tris %u: %u fast, %u full; verts %u) "
                    "not-ready %u captures %u refused %u recaptures %u interpreted %u clears %u audits %u (vtx changed %u)"
                    " patched %u (vtx %u, lists voided %u)"
                    " | runs: %zu kept, replays %u (%u of a run already drawn that frame; tris %u) captures %u interpreted %u lit %u vtx compared %u"
                    " | Bean lists run: props and guns %u, watch arm %u, characters (interpreter) %u",
            hdm_map.size(), hdm_bytes / 1048576.0, hdm_stat_replays, hdm_stat_tris, hdm_stat_fast, hdm_stat_full,
            hdm_stat_verts, hdm_stat_notready, hdm_stat_captures, hdm_stat_refused, hdm_stat_recapture, hdm_stat_interp,
            hdm_stat_clears, hdm_stat_audits, hdm_stat_changed, hdm_stat_patches, hdm_stat_patched_vtx,
            hdm_stat_patch_voided, nruns, hdm_stat_runs, hdm_stat_run_again, hdm_stat_run_tris,
            hdm_stat_run_caps, hdm_stat_run_interp, hdm_stat_run_lit, hdm_stat_vcmp, hdm_stat_dl_prop, hdm_stat_dl_gun,
            hdm_stat_dl_chr);
    if (hdm_mode() == 2) {
        fprintf(stderr, " | verify: lists %u vertices %u (mismatch %u) triangles %u (mismatch %u) hoist mismatch %u "
                        "vtx bytes changed %u (fast-run hoists re-derived by the interpreter %u)",
                hdm_ver_lists, hdm_ver_vtx, hdm_ver_vmis, hdm_ver_tri, hdm_ver_tmis, hdm_ver_smis, hdm_ver_bmis,
                hdm_ver_recomp);
        hdm_ver_lists = hdm_ver_vtx = hdm_ver_tri = hdm_ver_recomp = 0;
    }
    hdg_stats_print(); /* round 29 */
    fprintf(stderr, "\n");
    hdm_stat_replays = hdm_stat_tris = hdm_stat_fast = hdm_stat_full = hdm_stat_verts = hdm_stat_notready = 0;
    hdm_stat_captures = hdm_stat_refused = hdm_stat_recapture = hdm_stat_interp = hdm_stat_clears = 0;
    hdm_stat_audits = hdm_stat_changed = 0;
    hdm_stat_patches = hdm_stat_patched_vtx = hdm_stat_patch_voided = 0;
    hdm_stat_runs = hdm_stat_run_tris = hdm_stat_run_caps = hdm_stat_run_interp = hdm_stat_run_lit = hdm_stat_vcmp = 0;
    hdm_stat_run_again = hdm_stat_dl_prop = hdm_stat_dl_gun = hdm_stat_dl_chr = 0;
}
#endif /* PLATFORM_64BIT: round 19 */

#if defined(PLATFORM_64BIT)
/* ------------------------------------------------------------------ round 29
 * R12-1 option (a), docs/port-ios/39: G_HDMESH_EXT on the GPU. The sibling's
 * Route B (GoldenEye-Decomp-ios D-120..D-123: gfx_hdmesh, gfx_draw_state_prepare
 * (.., hdmesh), GfxHdMeshUniforms, GE_HDMESH_VERIFY), with Midas's own state
 * and per-vertex list:
 *   - the state is the interpreter's: gfx_sp_tri1_v runs its hoist only
 *     (hdg_state_only) - program, textures, samplers, depth, blend, viewport,
 *     the decal-pull term - and ge_tris_*, the reject, the cull, the fill model
 *     and the emission are skipped;
 *   - the per-draw constants come from gfx_tri_consts.inl, the same source text
 *     the CPU emission and the round 19 replay use, into GfxHdgUniforms
 *     (gfx_hdgpu.h states the contract);
 *   - the per-vertex work is the HD twin's vertex shader (gfx_opengl.cpp
 *     gl_hdg_vertex_shader): gfx_vtx_pos (MP, aspect pin, fog byte),
 *     gfx_sp_vertex's unlit half (short U/V, the vertex colour) and
 *     gfx_tri_emit.inl (decal pull, depth remap, y flip, texcoords, clamps,
 *     fog, pixel fog and far clip varyings, grayscale, combiner inputs), and
 *     ZMODE_DEC's three-pass stencil decal clip (gfx_opengl_draw_triangles'
 *     calls, its pushed copy made in the shader);
 *   - the GPU culls (front = CCW) and clips; the CPU's all-outside reject draws
 *     nothing either way, and its fog-gated far reject is the far clip
 *     fragment discard for the same draws (GE_FARCLIP=1 stays on the CPU).
 * Stays on the CPU path (the round 19/20 retained replay, gfx_hdm_fallback):
 * GE_HDMESH_GPU / Video.XblaMeshGpu off, GE_HDMESH_CPU=1, lit draws, the
 * deferred-XLU sorter's z-tested XLU draws (it sorts per triangle), the RDP
 * detail-texture LOD fraction (per triangle), the sky / rect / framebuffer
 * paths, the room cache capturing or walking, console-time pacing (its fill
 * model reads the interpreter's triangles), and a failed upload or twin. */
extern "C" {
int gfx_hdmesh_gpu =
#ifdef GE_IOS
    1;   /* Video.XblaMeshGpu: on by default on iOS */
#else
    0;   /* ...off elsewhere: the Mac oracle's pixels stay the CPU path's */
#endif
}
static uint32_t hdg_stat_draws, hdg_stat_tris, hdg_stat_idx, hdg_fb_lit, hdg_fb_xlu, hdg_fb_detail, hdg_fb_decal,
    hdg_fb_sky, hdg_fb_other, hdg_fb_gl, hdg_fb_nogpu;

static bool hdg_on(void) {
    static int env = -2;
    if (env == -2) {
        const char* e = getenv("GE_HDMESH_GPU");
        env = (e != NULL && e[0] != '\0') ? (e[0] != '0' ? 1 : 0) : -1;
    }
    return env >= 0 ? env != 0 : gfx_hdmesh_gpu != 0;
}

extern "C" void gfx_hdg_queue_upload(struct GfxHdMesh* m) {
    if (hdg_on()) {
        gfx_opengl_hdg_queue_upload(m); /* else the first GPU draw uploads it (the knob is live) */
    }
}

/* GE_HDMESH_VERIFY=1: the HD twin's vertex shader, transcribed into C++ line
 * for line (gl_hdg_vertex_shader), fed this draw's uniforms. */
struct HdgOut {
    float pos[4];
    float uv[2][2];
    float fog;
    float in[8][4];
};
static void hdg_shader_emulate(const GfxHdgUniforms& U, const Vtx* v, const bool used[2], int num_inputs, bool use_alpha,
                               HdgOut& o) {
    const float px = (float)v->v.ob[0], py = (float)v->v.ob[1], pz = (float)v->v.ob[2];
    float x = px * U.mp[0][0] + py * U.mp[1][0] + pz * U.mp[2][0] + U.mp[3][0];
    float y = px * U.mp[0][1] + py * U.mp[1][1] + pz * U.mp[2][1] + U.mp[3][1];
    float z = px * U.mp[0][2] + py * U.mp[1][2] + pz * U.mp[2][2] + U.mp[3][2];
    float w = px * U.mp[0][3] + py * U.mp[1][3] + pz * U.mp[2][3] + U.mp[3][3];
    x = (U.asp[1] * w + x) * U.asp[0];
    float fogv = U.fog[3];
    if (U.fog[2] > 0.5f) {
        float fw = w;
        if (fabsf(fw) < 0.001f) fw = 0.001f;
        float winv = 1.0f / fw;
        if (winv < 0.0f) winv = 32767.0f;
        fogv = floorf(clampf(z * winv * U.fog[0] + U.fog[1], 0.0f, 255.0f));
    }
    const float lodf = floorf((0.7f + clampf(w / 1024.0f, 0.0f, 1.0f) * 0.3f) * 255.0f) / 255.0f;
    if (U.dec[0] > 0.5f && w > U.dec[3]) z += U.dec[1] * U.dec[2] / (w - U.dec[2]);
    if (U.asp[3] > 0.5f) z = (z + w) / 2.0f;
    for (int t = 0; t < 2; t++) {
        if (!used[t]) continue;
        int Us = ((int)(float)v->v.tc[0] * (int)U.tsf[0]) >> 16, Vs = ((int)(float)v->v.tc[1] * (int)U.tsf[1]) >> 16;
        Us = (int16_t)Us;
        Vs = (int16_t)Vs;
        o.uv[t][0] = (((float)Us * U.uva[t][0] - U.uva[t][2]) * U.uvb[t][0] + U.uvb[t][1]) * U.uvb[t][2];
        o.uv[t][1] = (((float)Vs * U.uva[t][1] - U.uva[t][3]) * U.uvb[t][0] + U.uvb[t][1]) * U.uvb[t][3];
    }
    o.fog = fogv / 255.0f;
    const float col[4] = { v->v.cn[0] / 255.0f, v->v.cn[1] / 255.0f, v->v.cn[2] / 255.0f, v->v.cn[3] / 255.0f };
    for (int j = 0; j < num_inputs; j++) {
        const int kx = U.in_kind[j][0], ky = U.in_kind[j][1];
        for (int q = 0; q < 3; q++) {
            o.in[j][q] = kx == 0 ? U.in_const[j][q] : (kx == 1 ? col[q] : (kx == 2 ? col[3] : lodf));
        }
        o.in[j][3] = use_alpha ? (ky == 0 ? U.in_const[j][3] : (ky == 1 ? col[3] : (ky == 2 ? 0.0f : lodf))) : 0.0f;
    }
    o.pos[0] = x;
    o.pos[1] = y * U.asp[2];
    o.pos[2] = z;
    o.pos[3] = w;
}

static bool hdg_verify_on(void) {
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("GE_HDMESH_VERIFY");
        on = (e != NULL && e[0] == '1') ? 1 : 0;
    }
    return on != 0;
}

/* The CPU path's own per-vertex results for a sample of the draw's vertices
 * (gfx_vtx_pos, gfx_sp_vertex's U/V and colour, gfx_tri_emit.inl's arithmetic
 * with this draw's constants) against hdg_shader_emulate. Any difference is a
 * transcription or uniform bug: both sides are IEEE single in C++
 * (-ffp-contract=off), so the bar is equality; what then separates the GPU
 * path from the CPU path is the GPU's own float evaluation (D-121). */
static void hdg_verify(const GfxHdgUniforms& U, const GfxHdMesh* m, const GfxHdMeshDraw* d, const bool used[2],
                       int num_inputs, bool use_alpha, const float tc_su[2], const float tc_sv[2], const float tc_bu[2],
                       const float tc_bv[2], const float tc_p[2], const float tc_c[2], const float tc_iw[2],
                       const float tc_ih[2], bool dec_pull, float dec_pull_b, bool z01, bool invert_y) {
    static uint64_t draws = 0, nv = 0, bad_pos = 0, bad_uv = 0, bad_fog = 0, bad_in = 0;
    static double max_pos = 0.0, max_uv = 0.0;
    const Vtx* vv = (const Vtx*)m->vtx;
    const uint16_t* i16 = (const uint16_t*)m->idx;
    const uint32_t* i32 = (const uint32_t*)m->idx;
    const uint32_t step = d->count > 48 ? d->count / 48 : 1;
    GeVtxXform X;
    gfx_vtx_xform_init(&X);
    for (uint32_t k = d->first; k < d->first + d->count; k += step) {
        const uint32_t vi = m->idx32 ? i32[k] : i16[k];
        if (vi >= m->numvtx) {
            ++bad_pos;
            continue;
        }
        const Vtx* v = &vv[vi];
        struct LoadedVertex L;
        memset(&L, 0, sizeof(L));
        gfx_vtx_pos(&L, v->v.ob, X);
        const short Uu = v->v.tc[0] * rsp.texture_scaling_factor.s >> 16;
        const short Vv = v->v.tc[1] * rsp.texture_scaling_factor.t >> 16;
        L.u = Uu;
        L.v = Vv;
        L.color.r = v->v.cn[0];
        L.color.g = v->v.cn[1];
        L.color.b = v->v.cn[2];
        L.color.a = v->v.cn[3];
        /* gfx_tri_emit.inl, per vertex */
        float z = L.z, w = L.w;
        if (dec_pull && w > 4.0f * ge_dec_pull) {
            z += dec_pull_b * ge_dec_pull / (w - ge_dec_pull);
        }
        if (z01) {
            z = (z + w) / 2.0f;
        }
        const float cpu_pos[4] = { L.x, invert_y ? -L.y : L.y, z, w };
        HdgOut o;
        hdg_shader_emulate(U, v, used, num_inputs, use_alpha, o);
        ++nv;
        double dp = 0.0;
        for (int q = 0; q < 4; q++) {
            dp = std::max(dp, (double)fabsf(o.pos[q] - cpu_pos[q]));
        }
        if (dp > 0.0) {
            ++bad_pos;
            max_pos = std::max(max_pos, dp / std::max(1e-6, (double)fabsf(w)));
        }
        for (int t = 0; t < 2; t++) {
            if (!used[t]) continue;
            const float u = ((L.u * tc_su[t] - tc_bu[t]) * tc_p[t] + tc_c[t]) * tc_iw[t];
            const float vq = ((L.v * tc_sv[t] - tc_bv[t]) * tc_p[t] + tc_c[t]) * tc_ih[t];
            const double du = std::max(fabsf(u - o.uv[t][0]), fabsf(vq - o.uv[t][1]));
            if (du > 0.0) {
                ++bad_uv;
                max_uv = std::max(max_uv, du / (double)std::max(tc_iw[t], tc_ih[t]));
            }
        }
        if (ge_b2f[L.fog] != o.fog) {
            ++bad_fog;
        }
        for (int j = 0; j < num_inputs; j++) {
            float cpu[4] = { 0, 0, 0, 0 };
            for (int kk = 0; kk < 1 + (use_alpha ? 1 : 0); kk++) {
                const int kind = U.in_kind[j][kk];
                struct RGBA tmp;
                const struct RGBA* color;
                switch (kind) {
                    case 1:
                        color = &L.color;
                        break;
                    case 2:
                        tmp.r = tmp.g = tmp.b = L.color.a;
                        tmp.a = 0;
                        color = &tmp;
                        break;
                    case 3: {
                        const float distance_frac = std::max(0.f, std::min(w / 1024.f, 1.f));
                        tmp.r = tmp.g = tmp.b = tmp.a = (0.7f + distance_frac * 0.3f) * 255.f;
                        color = &tmp;
                        break;
                    }
                    default:
                        color = nullptr;
                        break;
                }
                if (kk == 0) {
                    for (int q = 0; q < 3; q++) {
                        cpu[q] = color ? ge_b2f[q == 0 ? color->r : (q == 1 ? color->g : color->b)] : U.in_const[j][q];
                    }
                } else {
                    cpu[3] = color ? ge_b2f[color->a] : U.in_const[j][3];
                }
            }
            const int nq = use_alpha ? 4 : 3;
            for (int q = 0; q < nq; q++) {
                if (cpu[q] != o.in[j][q]) {
                    ++bad_in;
                    break;
                }
            }
        }
    }
    if ((++draws % 600) == 0) {
        fprintf(stderr, "ge: hdgverify: %llu draws %llu vertices: pos differ %llu (max |d|/w %.3g), uv differ %llu (max %.3g texel), "
                        "fog differ %llu, inputs differ %llu\n", (unsigned long long)draws, (unsigned long long)nv,
                (unsigned long long)bad_pos, max_pos, (unsigned long long)bad_uv, max_uv, (unsigned long long)bad_fog,
                (unsigned long long)bad_in);
    }
}

/* false: the caller runs the draw's fallback (gfx_hdm_fallback) */
static bool gfx_hdmesh(const GfxHdMeshDraw* d) {
    if (!hdg_on()) {
        return false;
    }
    GfxHdMesh* m = d->mesh;
    if (!gfx_hdmesh_enabled || m == nullptr || !fast3d_ptr_ok(m) || m->state < 0) {
        hdg_fb_nogpu++;
        return false;
    }
    if ((rsp.geometry_mode & G_LIGHTING) != 0) {
        hdg_fb_lit++;
        return false;
    }
    if (roc_capturing != nullptr || roc_walk != nullptr || hdm_cap != nullptr || hdm_hw_pace()) {
        hdg_fb_other++;
        return false;
    }
    if (ge_sky_tri_active || ge_sky_pixdiv_active || ge_sky_persw_active || s_DrawingRect || gfx_ge_farclip_mode() == 1
        || s_XrayOn || ge_ortho_on == 1) { /* 1.1.0: the X-ray's per-triangle state and vertex pull, the ortho fold */
        hdg_fb_sky++;
        return false;
    }
    if (d->count < 3 || (uint64_t)d->first + d->count > m->numidx) {
        hdg_fb_other++;
        return false;
    }
    if ((rsp.geometry_mode & G_CULL_BOTH) == G_CULL_BOTH) {
        return true; /* gfx_sp_tri1_v culls every triangle */
    }
    if (gfx_ge_sub_hidden) {
        return true; /* G_SUBSCREEN_EXT 0x4000: a pass drawn nowhere (gfx_flush drops the CPU path's) */
    }
    /* the draw state, as the interpreter's next triangle would have it */
    gfx_flush();
    struct LoadedVertex dummy[3];
    memset(dummy, 0, sizeof(dummy));
    dummy[0].w = dummy[1].w = dummy[2].w = 1.0f;
    hdg_state_only = true;
    gfx_sp_tri1_v(&dummy[0], &dummy[1], &dummy[2], false);
    hdg_state_only = false;
    const GeTriHoist& S = ge_ts;
    if (S.prg == NULL) {
        hdg_fb_gl++;
        return false;
    }
    if (gfx_tri_state_is_xlu(S)) {
        hdg_fb_xlu++; /* the sorter (or the direct cut-out regime) takes these triangle by triangle */
        return false;
    }
    {
        static int hack = -1;
        if (hack < 0) {
            const char* e = getenv("GE_DETAILHACK");
            hack = (e != NULL && e[0] != '0') ? 1 : 0;
        }
        if (!hack && rdp.tex_lod && rdp.tex_detail && S.used_textures[1] && gfx_current_dimensions.height > 0) {
            hdg_fb_detail++; /* the RDP's LOD fraction is per triangle (gfx_tri_emit.inl) */
            return false;
        }
    }
    /* gfx_tri_consts.inl's locals, and the hoisted UV constants */
    const bool (&used_textures)[2] = S.used_textures;
    const uint32_t tm = S.tm;
    const bool use_alpha = S.use_alpha, use_fog = S.use_fog;
    const bool use_grayscale = S.use_grayscale;
    ColorCombiner* const comb = S.comb;
    const uint8_t num_inputs = S.num_inputs;
    const struct GfxClipParameters clip_parameters = S.clip_parameters;
    const bool dec_pull = S.dec_pull;
    const float dec_pull_b = S.dec_pull_b;
    const float (&tc_su)[2] = S.tc_su, (&tc_sv)[2] = S.tc_sv, (&tc_bu)[2] = S.tc_bu, (&tc_bv)[2] = S.tc_bv;
    const float (&tc_p)[2] = S.tc_p, (&tc_c)[2] = S.tc_c, (&tc_iw)[2] = S.tc_iw, (&tc_ih)[2] = S.tc_ih;
    const float (&tc_cs)[2] = S.tc_cs, (&tc_ct)[2] = S.tc_ct;
    const bool (&tc_clamps)[2] = S.tc_clamps, (&tc_clampt)[2] = S.tc_clampt;
#include "gfx_tri_consts.inl"
    GfxHdgUniforms U;
    memset(&U, 0, sizeof(U));
    GeVtxXform X; /* the interpreter's own: the vertex unit and the aspect k (s_GePresentAspect) */
    gfx_vtx_xform_init(&X);
    memcpy(U.mp, X.mp, sizeof(U.mp));
    U.asp[0] = X.aspect_on ? X.aspect_k : 1.0f;
    U.asp[1] = X.aspect_on ? X.aspect_ofs : 0.0f;
    U.asp[2] = clip_parameters.invert_y ? -1.0f : 1.0f;
    U.asp[3] = clip_parameters.z_is_from_0_to_1 ? 1.0f : 0.0f;
    U.fog[0] = (float)rsp.fog_mul;
    U.fog[1] = (float)rsp.fog_offset;
    U.fog[2] = (rsp.geometry_mode & G_FOG) ? 1.0f : 0.0f;
    U.fog[3] = (float)rdp.fog_color.a;
    U.fogrgb[0] = fog_rgb[0];
    U.fogrgb[1] = fog_rgb[1];
    U.fogrgb[2] = fog_rgb[2];
    U.pixfog[0] = pixfog_mul;
    U.pixfog[1] = pixfog_ofs;
    U.dec[0] = dec_pull ? 1.0f : 0.0f;
    U.dec[1] = dec_pull_b;
    U.dec[2] = ge_dec_pull;
    U.dec[3] = 4.0f * ge_dec_pull;
    U.tsf[0] = (float)rsp.texture_scaling_factor.s;
    U.tsf[1] = (float)rsp.texture_scaling_factor.t;
    for (int t = 0; t < 2; t++) {
        if (!used_textures[t]) {
            continue;
        }
        U.uva[t][0] = tc_su[t];
        U.uva[t][1] = tc_sv[t];
        U.uva[t][2] = tc_bu[t];
        U.uva[t][3] = tc_bv[t];
        U.uvb[t][0] = tc_p[t];
        U.uvb[t][1] = tc_c[t];
        U.uvb[t][2] = tc_iw[t];
        U.uvb[t][3] = tc_ih[t];
        U.clampst[t][0] = tc_clamps[t] ? tc_cs[t] : 0.0f;
        U.clampst[t][1] = tc_clampt[t] ? tc_ct[t] : 0.0f;
    }
    for (int q = 0; q < 4; q++) {
        U.gray[q] = gray[q];
    }
    for (int j = 0; j < num_inputs && (uint32_t)((j + 1) * nk) <= cin_n; j++) {
        const struct GeCinSlot& rgb = cin_slot[j * nk]; /* the plan's order: input j, then rgb / alpha */
        U.in_kind[j][0] = rgb.kind;
        U.in_const[j][0] = rgb.c[0];
        U.in_const[j][1] = rgb.c[1];
        U.in_const[j][2] = rgb.c[2];
        if (use_alpha) {
            const struct GeCinSlot& al = cin_slot[j * nk + 1];
            U.in_kind[j][1] = al.kind;
            U.in_const[j][3] = al.c[0];
        }
    }
    {
        const uint32_t cull = rsp.geometry_mode & G_CULL_BOTH;
        U.cull = cull == G_CULL_FRONT ? 1 : (cull == G_CULL_BACK ? 2 : 0);
    }
    U.invert_y = clip_parameters.invert_y ? 1 : 0;
#if defined(GE_VISION_3D)
    /* Phase 6 M3: the near law reaches the GPU route's vertices too, and the
     * viewmodel's nearest vertex is measured here when its lists take it */
    ge_stereo_near_uniform(U.stereo);
    ge_stat_verts += d->count;
    if (ge_st.gun_vtx && m->vtx != NULL && m->idx != NULL) {
        const Vtx* vv = (const Vtx*)m->vtx;
        for (uint32_t k = 0; k < d->count; k++) {
            const uint32_t ii = d->first + k;
            const uint32_t vi = m->idx32 ? ((const uint32_t*)m->idx)[ii] : ((const uint16_t*)m->idx)[ii];
            if (vi >= m->numvtx) {
                continue;
            }
            const short* ob = vv[vi].v.ob;
            const float w = ob[0] * X.mp[0][3] + ob[1] * X.mp[1][3] + ob[2] * X.mp[2][3] + X.mp[3][3];
            geVisionStereoNoteGunVertex(w);
        }
    }
#endif
    if (hdg_verify_on()) {
        hdg_verify(U, m, d, used_textures, num_inputs, use_alpha, tc_su, tc_sv, tc_bu, tc_bv, tc_p, tc_c, tc_iw, tc_ih,
                   dec_pull, dec_pull_b, clip_parameters.z_is_from_0_to_1, clip_parameters.invert_y);
    }
    if (!gfx_opengl_hdg_draw(S.prg, &U, m, d->first, d->count)) {
        hdg_fb_gl++;
        return false;
    }
    /* the twin goes on this install's prewarm list (Data/shaders.txt) */
    gfx_shader_prewarm_record(comb->shader_id0, (comb->shader_id1 | (tm * SHADER_OPT_TEXEL0_CLAMP_S)) | GFX_HDG_LIST_BIT);
    hdg_stat_draws++;
    hdg_stat_tris += d->count / 3u;
    hdg_stat_idx += d->count;
    g_PortHwLoad.tris += d->count / 3u; /* the fill model's triangle count (its areas need the CPU path) */
    return true;
}

/* the GE_HDMSTATS line's GPU part (gfx_hdm_frame_stats) */
static void hdg_stats_print(void) {
    GfxHdgGlStats g;
    gfx_opengl_hdg_stats(&g);
    fprintf(stderr, " | gpu (%s): draws %u tris %u verts %u, cpu fallbacks lit %u xlu %u detail %u decal %u sky %u other %u "
                    "gl %u off %u | meshes live %u uploads %u (%u KB, failed %u) released %u, twins %u (failed %u), "
                    "patched %u",
            hdg_on() ? "on" : "off", hdg_stat_draws, hdg_stat_tris, hdg_stat_idx, hdg_fb_lit, hdg_fb_xlu, hdg_fb_detail,
            hdg_fb_decal, hdg_fb_sky, hdg_fb_other, hdg_fb_gl, hdg_fb_nogpu, g.live, g.uploads, g.upload_kb, g.upload_fail,
            g.releases, g.twins, g.twin_fail, g.patched);
    hdg_stat_draws = hdg_stat_tris = hdg_stat_idx = 0;
    hdg_fb_lit = hdg_fb_xlu = hdg_fb_detail = hdg_fb_decal = hdg_fb_sky = hdg_fb_other = hdg_fb_gl = hdg_fb_nogpu = 0;
}
#endif /* PLATFORM_64BIT: round 29 */
