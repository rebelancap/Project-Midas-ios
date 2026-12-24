/* gfx_stereo.inl - ours (the Apple port): the visionOS 3D projection fold and
 * GE_MP_UPDATE, the one place MP_matrix is formed. Included once by
 * gfx_geometry.inl. */
#if defined(GE_VISION_3D)
/* ===========================================================================
 * visionOS STEREO 3D: the per-eye projection (Phase 6 M3, round 47;
 * docs/port-ios/64 §2.3/§2.4, docs/port-ios/67).
 *
 * The logic is perfect-dark-ios overlay patches 0030 (gfx_stereo_projection,
 * the two MP sites), 0032 (the class tags' reader), 0033 (the fold written in
 * the space the matrix consumes, D-060) and 0034 (THE NEAR LAW, D-061),
 * copied with the Midas deltas written in:
 *
 *   * GoldenEye's world projection is a plain guPerspectiveF with the camera
 *     in the MODELVIEW (fr.c), so no bg-space scale tag is needed (PD's
 *     bg_scale is always 1 here).
 *   * GE has no gun projection of its own: the viewmodel is drawn with the
 *     world P inside bondview2.c's portCamLatchGun bracket, so GUN is a SPAN
 *     (GE_DLSPAN_GUN_*), not a class of a load.
 *   * GE's sky is drawn as RDP triangles in screen space (sky.c ge_sky_push +
 *     gfx_rdp_triangle), which no matrix touches; the SKY rule (the world's
 *     far asymptote, a constant NDC shift) is applied there, in
 *     ge_stereo_sky_shift().
 *   * The near law's per-vertex correction runs in gfx_vtx_pos (the
 *     interpreter, the room cache's CPU replay and the hdmesh CPU replay all
 *     share it) AND in the HD-mesh GPU route's vertex shader (round 29), whose
 *     uniform is filled from the same four numbers (ge_stereo_near_uniform).
 *
 * The fold replaces P only where MP is formed, never in rsp.P_matrix (a
 * rewritten P compounds on a later G_MTX_MUL - sm64coopdx D-026). Row-vector
 * convention (v * MV * P), identical to PD's:
 *
 *     M'[3][0] = M[3][0] - e*a                    (eye offset, view x)
 *     M'[r][0] = M[r][0] + (a*e/C) * M[r][3]      (convergence skew, all rows)
 *
 * `e` is signed (+e = eye R), `C` the convergence, `a` = P[0][0] of the last
 * plain WORLD perspective. For a plain P this is exactly
 * eyeP[3][i] = P[3][i] - e*P[0][i] and eyeP[2][0] += -a*e/C.
 * ======================================================================== */
extern "C" int geVisionStereoFold(float* outOffset, float* outConvergence, float* outGunConvergence);
extern "C" void geVisionSetEye(int eye);
extern "C" int geVisionGetEye(void);
extern "C" int geVisionEyesPerFrame(void);
extern "C" void geVisionEyeBeginPair(void);
extern "C" void geVisionEyeNoteRender(void);
extern "C" void geVisionStereoNoteClass(int cls);
extern "C" void geVisionStereoNoteP33(int kind, float p33);
extern "C" void geVisionStereoNoteGunVertex(float depth);
extern "C" float geVisionStereoGunNear(void);
extern "C" void geVisionStereoNearLaw(float* outWorldN, float* outGunN, float* outKnee);
extern "C" void gfx_opengl_set_stereo_near(const float v[4]); /* gfx_opengl.cpp: the retained rooms' copy */

struct GeStereoState {
    int pending_class; /* the class the next projection LOAD takes (one-shot) */
    int p_class;       /* the class of the projection now in rsp.P_matrix */
    int flat_depth;    /* FLAT span nesting depth (watch inside an MP frame) */
    int gun_span;      /* inside the viewmodel bracket */
    int live;          /* the fold is on this eye (3D active) */
    float world_a;     /* P[0][0] of the last plain WORLD load; kept across eyes and frames */
    float cam_a;       /* the CAMERA's a, from the last baked (rooms) load: |col0|/|col3| */
    /* D-061, the per-vertex near clamp: armed by a WORLD fold, zero otherwise */
    float near_k, near_w0, near_q0, near_qm, near_dq;
    int gun_vtx;       /* the current MP is GUN-classed: note each vertex's w */
    /* Round 52 (doc 72 §A3): the WORLD fold's own law, kept so a no-Z draw
     * (a painted backdrop: Dam's mountains-and-sky set) can be sent to the
     * far asymptote and a z-buffered one back, without a new matrix load. */
    float world_k, law_w0, law_q0, law_qm, law_dq;
    int backdrop;      /* the near terms are the backdrop's right now */
};
static GeStereoState ge_st = { GE_DLCLASS_WORLD, GE_DLCLASS_WORLD, 0, 0, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0,
                               0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0 };
static unsigned long long ge_backdrop_arms; /* `3d state`: no-Z WORLD draws sent to infinity */

/* A baked View x P (D-060's shape; GE's rooms): View rigid, so column 3's xyz is
 * -View's z axis (unit) and column 0's length over it is the perspective's a,
 * exactly. 0 when the matrix is not that shape. */
static float gfx_stereo_baked_a(const float P[4][4]) {
    const float c3 = sqrtf(P[0][3] * P[0][3] + P[1][3] * P[1][3] + P[2][3] * P[2][3]);
    if (!(fabsf(c3 - 1.0f) < 0.01f)) {
        return 0.0f;
    }
    return sqrtf(P[0][0] * P[0][0] + P[1][0] * P[1][0] + P[2][0] * P[2][0]) / c3;
}
/* The world's far asymptote's a: the camera's (rooms), else the last plain load's. */
static inline float gfx_stereo_cam_a(void) {
    return ge_st.cam_a != 0.0f ? ge_st.cam_a : ge_st.world_a;
}

/* Exact: every guPerspectiveF zero is written as a zero by guMtxF2L and read
 * back as a zero (PD 0033 gfx_stereo_p_is_plain). */
static bool gfx_stereo_p_is_plain(const float P[4][4]) {
    return P[0][1] == 0.0f && P[0][2] == 0.0f && P[0][3] == 0.0f && P[1][0] == 0.0f && P[1][2] == 0.0f &&
           P[1][3] == 0.0f && P[2][3] == -1.0f && P[3][0] == 0.0f && P[3][1] == 0.0f && P[3][3] == 0.0f;
}

/* D-061: 1/d softly saturated at qm, C1 and monotone, one divide. */
static inline float gfx_stereo_soft_q(float q, float q0, float qm, float dq) {
    if (q <= q0 || dq <= 0.0f) {
        return q;
    }
    return qm - dq / (1.0f + (q - q0) / dq);
}

/* D-064 (round 56, PD overlay 0035): the crosshair's depth span. Sticky from
 * a depth tag (payload >= GE_DLDEPTH_BASE) to GE_DLSPAN_DEPTH_END; every
 * rectangle inside is shifted per eye by the world fold's disparity at that
 * view depth (gfx_draw_rectangle). q = 1/d in view units, 0 = the far asymptote. */
static int ge_depth_span;
static float ge_depth_q;
static float ge_depth_last = -1.0f;          /* `3d state`: view depth of the last span (0 = far) */
static unsigned long long ge_depth_rects;    /* `3d state`: rectangles shifted */
static float ge_depth_dx_last;               /* `3d state`: eye R's NDC shift (round 58: not the last eye's) */
extern "C" void gfx_stereo_xhair(float* depth, unsigned long long* rects, float* dx) {
    if (depth) *depth = ge_depth_last;
    if (rects) *rects = ge_depth_rects;
    if (dx) *dx = ge_depth_dx_last;
}

/** The tag reader (G_NOOP with GE_DLTAG_MAGIC in w1's high half). */
static void gfx_stereo_dl_tag(uint32_t w1) {
    const uint32_t pl = GE_DLTAG_PAYLOAD(w1);
    if (pl >= GE_DLDEPTH_BASE) {
        ge_depth_span = 1;
        if (pl == GE_DLDEPTH_FAR) {
            ge_depth_q = 0.0f;
            ge_depth_last = 0.0f;
        } else {
            const float d = (float)(pl - GE_DLDEPTH_BASE) * 0.25f;
            ge_depth_q = 1.0f / (d > 1.0f ? d : 1.0f);
            ge_depth_last = d;
        }
        return;
    }
    if (pl == GE_DLSPAN_DEPTH_END) {
        ge_depth_span = 0;
        return;
    }
    switch (pl) {
        case GE_DLSPAN_FLAT_BEGIN: ge_st.flat_depth++; break;
        case GE_DLSPAN_FLAT_END: if (ge_st.flat_depth > 0) ge_st.flat_depth--; break;
        case GE_DLSPAN_GUN_BEGIN: ge_st.gun_span = 1; break;
        case GE_DLSPAN_GUN_END: ge_st.gun_span = 0; break;
        case GE_DLCLASS_SKY: ge_st.pending_class = GE_DLCLASS_SKY; break;
        case GE_DLCLASS_GUN: ge_st.pending_class = GE_DLCLASS_GUN; break;
        case GE_DLCLASS_FLAT: ge_st.pending_class = GE_DLCLASS_FLAT; break;
        default: ge_st.pending_class = GE_DLCLASS_WORLD; break;
    }
}

/** Top of every eye's walk: both eyes read the same tags from the same state. */
static void gfx_stereo_reset_classes(void) {
    ge_st.pending_class = GE_DLCLASS_WORLD;
    ge_st.p_class = GE_DLCLASS_WORLD;
    ge_st.flat_depth = 0;
    ge_st.gun_span = 0;
    ge_st.near_k = 0.0f;
    ge_st.gun_vtx = 0;
    ge_depth_span = 0;
    float e = 0.0f, c = 0.0f, g = 0.0f;
    ge_st.live = geVisionStereoFold(&e, &c, &g);
    const float z[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    gfx_opengl_set_stereo_near(z); /* 2D, and each eye's start: no clamp until a WORLD fold */
}

static inline int gfx_stereo_class_now(void) {
    if (ge_st.flat_depth > 0) {
        return GE_DLCLASS_FLAT;
    }
    if (ge_st.gun_span) {
        return GE_DLCLASS_GUN;
    }
    return ge_st.p_class;
}

/**
 * The eye's projection from the mono one. Returns false when 3D is off (out
 * untouched). PD 0030/0033/0034's gfx_stereo_projection with GE's classes.
 */
static int ge_stereo_counting = 1; /* 0 while a span boundary re-folds the live MP */
static void ge_stereo_backdrop_sync(void);
static bool gfx_stereo_projection(const float P[4][4], const float mv[4][4], float out[4][4]) {
    ge_st.near_k = 0.0f;
    ge_st.world_k = 0.0f;
    ge_st.backdrop = 0;
    ge_st.gun_vtx = 0;
    float e = 0.0f, conv = 0.0f, gunConv = 0.0f;
    if (!ge_st.live || !geVisionStereoFold(&e, &conv, &gunConv)) {
        return false;
    }
    memcpy(out, P, 16 * sizeof(float));
    /* Classified even at 0 %, so the class counters read the scene whatever
     * the depth (PD counted only when e != 0). */
    const int cls = gfx_stereo_class_now();
    if (ge_stereo_counting) {
        geVisionStereoNoteClass(cls);
    }
    if (cls == GE_DLCLASS_GUN) {
        ge_st.gun_vtx = 1; /* D-060: measure the viewmodel's nearest vertex */
    }
    if (e == 0.0f || cls == GE_DLCLASS_FLAT) {
        /* Stereo Depth 0 %: the mono projection in both eyes, bit for bit;
         * FLAT: untouched, identical in both eyes, on the panel. */
        return true;
    }
    const bool plain = gfx_stereo_p_is_plain(P);
    float a = plain ? P[0][0] : gfx_stereo_baked_a(P);
    if (a == 0.0f) {
        a = gfx_stereo_cam_a();
    }
    if (a == 0.0f || conv <= 0.0f) {
        return false;
    }

    float C = conv;
    float eEye = e;
    if (cls == GE_DLCLASS_GUN) {
        /* D-060: converge at the viewmodel's own NEAREST vertex, measured
         * over the last frame and frozen for the pair; the model origin's
         * depth when nothing was measured (PD's fallback); the A/B's fixed
         * plane when `3d gunconv` set one. */
        float d = geVisionStereoGunNear();
        if (!(d > 1.0f)) {
            d = fabsf(mv[3][2]);
            if (!(d > 1.0f)) {
                d = 1.0f;
            }
            if (d > 4000.0f) {
                d = 4000.0f;
            }
        }
        C = (gunConv > 0.0f) ? gunConv : d;
        eEye = e * C / conv;
    }

    if (cls != GE_DLCLASS_SKY) {
        out[3][0] -= eEye * a; /* the eye offset; SKY keeps only the skew */
    }
    float skew;
    if (cls == GE_DLCLASS_SKY) {
        /* The world's far asymptote, whatever this matrix's own a is. */
        skew = gfx_stereo_cam_a() * e / conv;
    } else {
        skew = a * eEye / C;
    }

    /* D-061: THE NEAR LAW (PD 0034, verbatim in substance). */
    float worldN = 0.0f, gunN = 0.0f, knee = 0.0f;
    geVisionStereoNearLaw(&worldN, &gunN, &knee);
    if (cls == GE_DLCLASS_GUN) {
        /* The gun's far end at -U*gunN in front of the panel: a rigid move
         * along the view axis, in the WORLD's a (the plane matched is a world
         * depth). */
        const float aw = (gfx_stereo_cam_a() != 0.0f) ? gfx_stereo_cam_a() : a;
        skew -= (1.0f + gunN) * aw * e / conv;
    } else if (cls == GE_DLCLASS_WORLD) {
        ge_st.world_k = a * eEye;
        ge_st.law_q0 = ge_st.law_qm = ge_st.law_dq = ge_st.law_w0 = 0.0f;
        if (worldN > 0.0f) {
            ge_st.law_qm = (1.0f + worldN) / C;
            ge_st.law_q0 = (1.0f + worldN * knee) / C;
            ge_st.law_dq = ge_st.law_qm - ge_st.law_q0;
            ge_st.law_w0 = (ge_st.law_q0 > 0.0f) ? 1.0f / ge_st.law_q0 : 0.0f;
        }
        ge_stereo_backdrop_sync();
    }

    for (int r = 0; r < 4; r++) {
        out[r][0] += skew * out[r][3];
    }
    return true;
}

/* Round 52 (doc 72 §A3): THE BACKDROP. Dam's "far mountains" and the sky
 * band above them are a painted BG set drawn FIRST with the z-buffer off
 * (vp3dprobe: zbuf=0, view w 200-270 = 10-13 m of world), and everything
 * else paints over it. In mono that reads as infinitely far; folded as world
 * it sat 10 m away - after the scale fix still in FRONT of the 3D mountains
 * and the trees that cover it, which is the "blurry, doubled, weird" Austin
 * saw. A no-Z WORLD draw is therefore put at the far asymptote, the sky's
 * own disparity: the per-vertex term becomes clip x += k (k = a*e), i.e.
 * 1/d -> 0, through the same near-law channel on every path (interpreter,
 * room cache CPU/GPU, HD mesh CPU/GPU: (k, q0 -> 0, qm -> 0) in the shaders).
 * Z-buffered draws keep the world law. GE_VP3D_NOBACKDROP=1 turns it off. */
static void ge_stereo_backdrop_sync(void) {
    static int off = -1;
    if (off < 0) {
        const char* e = getenv("GE_VP3D_NOBACKDROP");
        off = (e != NULL && atoi(e) != 0) ? 1 : 0;
    }
    const int bd = (!off && ge_st.world_k != 0.0f && (rsp.geometry_mode & G_ZBUFFER) == 0) ? 1 : 0;
    if (bd) {
        ge_st.near_k = ge_st.world_k;
        ge_st.near_q0 = 1e-12f;
        ge_st.near_qm = 2e-12f;
        ge_st.near_dq = 1e-12f;
        ge_st.near_w0 = 3.0e38f;
        if (!ge_st.backdrop) ge_backdrop_arms++;
    } else if (ge_st.law_w0 > 0.0f) {
        ge_st.near_k = ge_st.world_k;
        ge_st.near_q0 = ge_st.law_q0;
        ge_st.near_qm = ge_st.law_qm;
        ge_st.near_dq = ge_st.law_dq;
        ge_st.near_w0 = ge_st.law_w0;
    } else {
        ge_st.near_k = 0.0f;
    }
    ge_st.backdrop = bd;
}
extern "C" unsigned long long gfx_stereo_backdrop_arms(void) {
    return ge_backdrop_arms;
}

static void ge_stereo_near_uniform(float u[4]);

/** MP = MV * (the eye's P). The only two sites that form MP call this. */
static void gfx_stereo_update_mp(const float mv[4][4]) {
    float eyeP[4][4];
    if (gfx_stereo_projection(rsp.P_matrix, mv, eyeP)) {
        gfx_matrix_mul(rsp.MP_matrix, mv, eyeP);
    } else {
        gfx_matrix_mul(rsp.MP_matrix, mv, rsp.P_matrix);
    }
    if (ge_st.live) {
        float u[4];
        ge_stereo_near_uniform(u);
        gfx_opengl_set_stereo_near(u);
    }
}
#define GE_MP_UPDATE(mv) gfx_stereo_update_mp(mv)

/** A span boundary changes the class of the CURRENT MP: re-fold it now, so a
 *  draw right after BEGIN/END without a matrix command of its own is right. */
static void gfx_stereo_refold_current(void) {
    if (ge_st.live && rsp.modelview_matrix_stack_size > 0) { /* 2D: untouched, bit for bit */
        ge_stereo_counting = 0;
        GE_MP_UPDATE(rsp.modelview_matrix_stack[rsp.modelview_matrix_stack_size - 1]);
        ge_stereo_counting = 1;
    }
}

/** D-061's per-vertex correction (clip x), before the aspect adjustment. */
static inline __attribute__((always_inline)) float gfx_stereo_near_dx(float w) {
    if (ge_st.near_k != 0.0f && w > 0.0f && w < ge_st.near_w0) {
        const float qp = gfx_stereo_soft_q(1.0f / w, ge_st.near_q0, ge_st.near_qm, ge_st.near_dq);
        return ge_st.near_k * (1.0f - w * qp);
    }
    return 0.0f;
}

/** SKY (the RDP triangle path): the world's far asymptote as a constant NDC
 *  x shift, before the aspect adjustment - where a world vertex's own x/w is.
 *  Derivation: a world point at view depth d moves a*e*(1/C - 1/d) in NDC
 *  under the fold; at d -> infinity that is +a*e/C (uncrossed for eye R). */
static float ge_stereo_sky_shift(void) {
    if (!ge_st.live || ge_st.flat_depth > 0) {
        return 0.0f;
    }
    float e = 0.0f, conv = 0.0f, gunConv = 0.0f;
    if (!geVisionStereoFold(&e, &conv, &gunConv) || e == 0.0f || conv <= 0.0f || gfx_stereo_cam_a() == 0.0f) {
        return 0.0f;
    }
    /* GE_VP3D_SKYGAIN=<x> (dev instrument): scale the sky's shift so the
     * gate can see the path take effect on a low-texture sky */
    static float gain = -1.0f;
    if (gain < 0.0f) {
        const char* g = getenv("GE_VP3D_SKYGAIN");
        gain = (g != NULL && atof(g) > 0.0) ? (float)atof(g) : 1.0f;
    }
    return gfx_stereo_cam_a() * e / conv * gain;
}

/** The HD-mesh GPU route's copy of the near clamp: (k, q0, qm, dq). */
static void ge_stereo_near_uniform(float u[4]) {
    if (ge_st.near_k != 0.0f) {
        u[0] = ge_st.near_k;
        u[1] = ge_st.near_q0;
        u[2] = ge_st.near_qm;
        u[3] = ge_st.near_dq;
    } else {
        u[0] = u[1] = u[2] = u[3] = 0.0f;
    }
}
/* `3d state` (any thread, a plain read): the world camera's a, for the gate's
 * far-asymptote arithmetic */
extern "C" float gfx_stereo_world_a(void) {
    return gfx_stereo_cam_a();
}
static uint32_t ge_stat_verts; /* per eye: vertices transformed (CPU) + indices drawn (GPU route) */
static int ge_walk_pass;       /* gfx_run_eye's pass: 0 = 2D, 1 = eye L, 2 = eye R */
#else
#define GE_MP_UPDATE(mv) gfx_matrix_mul(rsp.MP_matrix, (mv), rsp.P_matrix)
#endif
