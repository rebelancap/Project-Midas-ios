/* gfx_tri.inl - gfx_sp_tri1: reject / cull, the hoisted per-state derivation,
 * vertex emission and the deferred-XLU capture; gfx_sp_tri4. Part of
 * gfx_pc.cpp's translation unit (its debug probes are in gfx_debug.inl). */

/* G_XRAY_EXT: one triangle's render state swapped for the tint's - combine
 * PRIM / PRIM alpha (color_comb(0, 0, 0, G_CCMUX_PRIMITIVE) | alpha_comb(0,
 * 0, 0, G_ACMUX_PRIMITIVE) << 16), a translucent 1-cycle blender, prim = the
 * tint - and put back when the triangle is done (the depth func is set in
 * the state block below) */
struct GeXrayTri {
    bool on;
    uint64_t cm;
    uint32_t oml, omh;
    struct RGBA prim;
    GeXrayTri() : on(s_XrayOn) {
        if (on) {
            cm = rdp.combine_mode;
            oml = rdp.other_mode_l;
            omh = rdp.other_mode_h;
            prim = rdp.prim_color;
            rdp.combine_mode = ((uint64_t)G_CCMUX_PRIMITIVE << 13) | ((uint64_t)G_ACMUX_PRIMITIVE << (9 + 16));
            rdp.other_mode_l = G_RM_XLU_SURF | G_RM_XLU_SURF2;
            rdp.other_mode_h = (omh & ~(3U << G_MDSFT_CYCLETYPE)) | G_CYC_1CYCLE;
            rdp.prim_color = s_XrayTint;
        }
    }
    ~GeXrayTri() {
        if (on) {
            rdp.combine_mode = cm;
            rdp.other_mode_l = oml;
            rdp.other_mode_h = omh;
            rdp.prim_color = prim;
        }
    }
};

#include "gfx_debug.inl"

/* GE_ORTHO + GE_ORTHOWALLS (harness_ortho.c): fold a wall triangle down onto
 * the floor so a top-down map capture shows the walls as a textured band.
 * The box is orthographic (w = 1), so clip space is world space scaled per
 * axis: x by 1/hw, y (= -world z) by 1/hh, z (depth) by 2/height, z = -1 at
 * the slice's top. The test and the fold run in world units; the copies leave
 * the shared vertices (a floor's) alone. Returns true with the folded copies. */
extern "C" int portOrthoWallParams(float* hw, float* hh, float* height, float* width);
static int ge_ortho_on = -1; /* -1 not asked yet, 0 never set, 1 on */
static bool ge_ortho_wall_fold(struct LoadedVertex* const v[3], struct LoadedVertex out[3]) {
    int& on = ge_ortho_on;
    float hw, hh, hgt, wid;
    if (on == 0) {
        return false;
    }
    if (!portOrthoWallParams(&hw, &hh, &hgt, &wid)) {
        on = (on == -1) ? 0 : on;   /* never set: stop asking */
        return false;
    }
    on = 1;
    /* the box's w is a constant > 0 (harness_ortho.c scales the matrix for
     * precision): the same on all three, or it is not the capture's box */
    const float w0 = v[0]->w;
    if (w0 <= 0.0f || fabsf(v[1]->w - w0) > 1e-4f * w0 || fabsf(v[2]->w - w0) > 1e-4f * w0) {
        return false;
    }
    float p[3][3];
    for (int i = 0; i < 3; i++) {
        p[i][0] = v[i]->x / w0 * hw;
        p[i][1] = v[i]->y / w0 * hh;
        p[i][2] = v[i]->z / w0 * hgt * 0.5f;
    }
    const float ax = p[1][0] - p[0][0], ay = p[1][1] - p[0][1], az = p[1][2] - p[0][2];
    const float bx = p[2][0] - p[0][0], by = p[2][1] - p[0][1], bz = p[2][2] - p[0][2];
    const float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
    const float nlen = sqrtf(nx * nx + ny * ny + nz * nz);
    const float flat = sqrtf(nx * nx + ny * ny);
    if (nlen < 1e-3f || fabsf(nz) > 0.3f * nlen || flat < 1e-6f) {
        return false;   /* a floor, a ramp, a ceiling, or degenerate: as it is */
    }
    const float fx = nx / flat, fy = ny / flat;
    for (int i = 0; i < 3; i++) {
        float up = (1.0f - v[i]->z / w0) * 0.5f;   /* 0 at the slice's bottom, 1 at its top */
        up = (up < 0.0f) ? 0.0f : (up > 1.0f) ? 1.0f : up;
        out[i] = *v[i];
        out[i].x = v[i]->x + fx * wid * up / hw * w0;
        out[i].y = v[i]->y + fy * wid * up / hh * w0;
        out[i].clip_rej = (uint8_t)((out[i].x < -w0 ? 1 : 0) | (out[i].x > w0 ? 2 : 0) |
                                    (out[i].y < -w0 ? 4 : 0) | (out[i].y > w0 ? 8 : 0) | (v[i]->clip_rej & 32));
    }
    return true;
}

/* GE solid-core XLU (the cut-out class): does combiner input j, an LOD
 * fraction, enter the alpha combiner only as the blend factor between the two
 * texels - (TEXEL_a - TEXEL_b) * lod + TEXEL_b - in every cycle that reads it? */
static bool ge_alpha_lod_is_lerp(const ColorCombiner* comb, int j) {
    const uint8_t in = (uint8_t)(SHADER_INPUT_1 + j);
    for (int i = 0; i < 2; i++) {
        const uint32_t f = (uint32_t)((comb->shader_id0 >> (i * 32 + 16)) & 0xffffu);
        const uint8_t A = f & 0xf, B = (f >> 4) & 0xf, C = (f >> 8) & 0xf, D = (f >> 12) & 0xf;
        if (A == in || B == in || D == in) {
            return false;
        }
        if (C == in && !((A == SHADER_TEXEL0 || A == SHADER_TEXEL1) && (B == SHADER_TEXEL0 || B == SHADER_TEXEL1) && D == B)) {
            return false;
        }
    }
    return true;
}

/* ---- round 19 (docs/port-ios/28): gfx_sp_tri1's pieces that the Bean
 * hdmesh replay (gfx_hdm_replay) shares. The interpreter calls exactly these
 * functions, so the replay's decisions and floats are the interpreter's by
 * construction, not by transcription. */

/* the all-three-outside reject (G_NO_CLIPPING_EXT is the caller's test) */
static inline __attribute__((always_inline)) bool gfx_tri_rejected(const struct LoadedVertex* v1, const struct LoadedVertex* v2,
                                                                   const struct LoadedVertex* v3) {
    const uint8_t rej = v1->clip_rej & v2->clip_rej & v3->clip_rej;
    bool reject = (rej & ~32u) != 0;
    if (!reject && (rej & 32u)) {
        /* All three verts are past the far plane: reject only when the
         * blender takes no fog, since the N64 still draws fogged far
         * geometry in pure fog colour. GE_FARCLIP=1 always rejects and
         * GE_FARCLIP=0 never does. */
        const int farclip = gfx_ge_farclip_mode();
        if (ge_xray_far()) {
            reject = false;   /* a spectator's X-ray body at any range (depth-clamped) */
        } else if (farclip == 1) {
            reject = true;
        } else if (farclip == 2) {
            const bool blender_fog = ((rdp.other_mode_l >> 30) == G_BL_CLR_FOG) ||
                                     ((rdp.other_mode_l >> 26) == G_BL_A_FOG);
            reject = !blender_fog;
        }
    }
    return reject;
}

/* the backface cross product, signs folded (the caller switches on the mode) */
static inline __attribute__((always_inline)) float gfx_tri_cross(const struct LoadedVertex* v1, const struct LoadedVertex* v2,
                                                             const struct LoadedVertex* v3) {
    const float w1 = v1->w, w2 = v2->w, w3 = v3->w;
    const float ax = v1->x * w2 - v2->x * w1, ay = v1->y * w2 - v2->y * w1;
    const float bx = v3->x * w2 - v2->x * w3, by = v3->y * w2 - v2->y * w3;
    float cross = ax * by - ay * bx;
    if (w1 * w3 < 0.0f) {
        cross = -cross;
    }

    if ((v1->w < 0) ^ (v2->w < 0) ^ (v3->w < 0)) {
        // If one vertex lies behind the eye, negating cross will give the correct result.
        // If all vertices lie behind the eye, the triangle will be rejected anyway.
        cross = -cross;
    }
    return cross;
}

/* The hoisted per-triangle draw state (upstream's gfx_sp_tri1 function static
 * `ts`), at file scope because the hdmesh replay and the GPU route read it.
 * Everything here stands while ge_state_serial and the fingerprint do. */
struct GeTriHoist {
    unsigned serial;
    uint32_t fp;
    bool depth_test, depth_update, depth_compare, depth_source_prim;
    uint16_t zmode;
    uint8_t depth_mode;
    bool use_alpha, use_fog, use_pixfog, use_grayscale, use_modulate;
    ColorCombiner* comb;
    uint32_t tm;
    uint32_t tex_width[2], tex_height[2], tex_width2[2], tex_height2[2];
    struct ShaderProgram* prg;
    uint8_t num_inputs;
    bool used_textures[2];
    struct GfxClipParameters clip_parameters;
    bool dec_pull;
    float dec_pull_b;
    bool xlu_cut; /* the program carries SHADER_OPT_GE_XLU_CUT */
    /* the per-texture UV constants (tc_*): same inputs as the derived state
     * above (tile, other mode, texture size, is_rect) */
    float tc_su[2], tc_sv[2], tc_bu[2], tc_bv[2], tc_p[2], tc_c[2], tc_iw[2], tc_ih[2], tc_cs[2], tc_ct[2];
    bool tc_clamps[2], tc_clampt[2];
};
static GeTriHoist ge_ts;

/* the hoist's fingerprint of the non-serial inputs */
static inline __attribute__((always_inline)) uint32_t gfx_tri_fp(bool is_rect) {
    return (s_RectFontGlyph ? 0x5BD1E995u : 0u) ^ ((is_rect ? 1u : 0u) | (s_DrawingRect ? 2u : 0u) | (ge_sky_tri_active ? 4u : 0u)
        | (ge_sky_persw_active ? 8u : 0u) | (fbActive ? 16u : 0u) | (ge_sky_pixdiv_active ? 32u : 0u)
        /* TWO bits: mode 2 ("trilinear") mips draws mode 1 does not, so
         * collapsing 1 and 2 to one bit would let a hoisted per-triangle
         * state survive a bilinear<->trilinear switch unchanged. */
        | ((gfx_mipmaps & 3u) << 7) | (gfx_filter_2d ? 64u : 0u)
        /* the texrect's UV span decides its wrap mode (the "one copy of its
         * texture" override below), so two rects on one texture and one tile
         * - a tiling strip, then an icon - must not share a hoisted state */
        | (s_RectGlyphBorder ? 256u << 23 : 0u)
        | (s_RectUvValid
               ? ((((((uint32_t) s_RectUvS0 * 31u + (uint32_t) s_RectUvS1) * 31u + (uint32_t) s_RectUvT0) * 31u
                    + (uint32_t) s_RectUvT1) << 9) | 512u)
               : 0u));
}

static float ge_dec_pull = -1.0f; /* GE_DEC_PULL, read on gfx_sp_tri1's first call */

/* May this state's triangles go to the deferred-XLU sorter or the direct
 * cut-out regime? Both are per-triangle work of gfx_sp_tri1_v, so the replay's
 * fast run and the GPU route leave such draws to it. */
static inline bool gfx_tri_state_is_xlu(const GeTriHoist& s) {
    return !dxlu_closed && (gfx_dxlu_enabled() || gfx_dxlu_core_direct() != 0)
        && s.use_alpha && s.depth_test && s.depth_compare && !s.depth_update;
}

#if defined(PLATFORM_64BIT)
/* GE_HDMCACHE_VERIFY=1: the hoist a triangle was drawn with (ge_ts) is the one
 * the hdmesh replay's fast run reads (gfx_hdm_fast_run). Round 20: when the
 * replay would have taken the fast run for this triangle (gfx_hdm_fast_ready
 * before it), `ref` is the hoist as it stood THEN, so a recompute the
 * interpreter does anyway (a texture slot flag the combiner does not sample)
 * is checked to re-derive the same state. */
static inline bool gfx_hdm_fast_ready(void);
static void hdm_verify_hoist(const GeTriHoist& ref) {
    const GeTriHoist& s = ge_ts;
    bool same = s.tm == ref.tm && s.use_alpha == ref.use_alpha && s.use_fog == ref.use_fog
        && s.use_pixfog == ref.use_pixfog && s.use_grayscale == ref.use_grayscale && s.comb == ref.comb
        && s.num_inputs == ref.num_inputs && s.clip_parameters.z_is_from_0_to_1 == ref.clip_parameters.z_is_from_0_to_1
        && s.clip_parameters.invert_y == ref.clip_parameters.invert_y && s.dec_pull == ref.dec_pull
        && memcmp(&s.dec_pull_b, &ref.dec_pull_b, sizeof(float)) == 0;
    for (int i = 0; i < 2; i++) {
        /* a slot the shader does not sample keeps whatever it had (nothing
         * reads the sizes or the tc_* of an unused slot) */
        same = same && s.used_textures[i] == ref.used_textures[i]
            && (!s.used_textures[i]
                || (s.tex_width[i] == ref.tex_width[i] && s.tex_height[i] == ref.tex_height[i]
                    && s.tex_width2[i] == ref.tex_width2[i] && s.tex_height2[i] == ref.tex_height2[i]
                    && s.tc_su[i] == ref.tc_su[i] && s.tc_sv[i] == ref.tc_sv[i] && s.tc_bu[i] == ref.tc_bu[i]
                    && s.tc_bv[i] == ref.tc_bv[i] && s.tc_p[i] == ref.tc_p[i] && s.tc_c[i] == ref.tc_c[i]
                    && s.tc_iw[i] == ref.tc_iw[i] && s.tc_ih[i] == ref.tc_ih[i] && s.tc_cs[i] == ref.tc_cs[i]
                    && s.tc_ct[i] == ref.tc_ct[i] && s.tc_clamps[i] == ref.tc_clamps[i]
                    && s.tc_clampt[i] == ref.tc_clampt[i]));
    }
    if (!same) {
        hdm_ver_smis++;
    }
}
#endif

static void gfx_sp_tri1_v(struct LoadedVertex* v1, struct LoadedVertex* v2, struct LoadedVertex* v3, bool is_rect);

/* round 19: the slot form (G_TRI1 / G_TRI4 / rects): a Bean fallback's first
 * run records its triangles here */
static void gfx_sp_tri1(uint8_t vtx1_idx, uint8_t vtx2_idx, uint8_t vtx3_idx, bool is_rect) {
#if defined(PLATFORM_64BIT)
    if (hdm_cap != nullptr) {
        hdm_cap_tri(vtx1_idx, vtx2_idx, vtx3_idx, is_rect);
    }
#endif
    gfx_sp_tri1_v(&rsp.loaded_vertices[vtx1_idx], &rsp.loaded_vertices[vtx2_idx], &rsp.loaded_vertices[vtx3_idx], is_rect);
}

static void gfx_sp_tri1_v(struct LoadedVertex* v1, struct LoadedVertex* v2, struct LoadedVertex* v3, bool is_rect) {
    if (!ge_dbg_tri_scanned) {
        ge_dbg_tri_scanned = true;
        ge_dbg_tri_on = ge_dbg_tri_scan();
    }
    const GeXrayTri xray_tri;   /* G_XRAY_EXT: no-op unless an X-ray stretch runs */
    ge_flush_origin = is_rect ? 1u : (ge_tri_origin & 15u);
    roc_stat_tri_origin[ge_flush_origin]++;
    {   /* GE_ORTHOWALLS: a wall folds flat (ge_ortho_wall_fold) */
        static struct LoadedVertex folded[3];
        struct LoadedVertex* const in[3] = { v1, v2, v3 };
        if (!is_rect && ge_ortho_wall_fold(in, folded)) {
            v1 = &folded[0];
            v2 = &folded[1];
            v3 = &folded[2];
        }
    }
    struct LoadedVertex* v_arr[3] = { v1, v2, v3 };
    /* room cache capture: a rejected / culled triangle still runs the state
     * and emission path so it can be recorded, then its floats are dropped */
    bool roc_drop = false;

#if defined(PLATFORM_64BIT)
    /* round 29 (docs/port-ios/39): the GPU HD mesh path (gfx_hdmesh) asks for
     * the draw state only - no reject, cull, counters, fill model or emission */
    if (!hdg_state_only) {
#endif
    ge_tris_submitted++;
#if defined(GE_VISION_3D)
    {
        /* Round 52 (doc 72 §A3) dev probe: GE_VP3D_PROBE=<ndc x>,<ndc y> logs
         * every eye-L triangle covering that point (class, w's, texture #) once
         * every 120 eye-L walks. Run with GE_HDMESH_GPU=0 GE_ROOMCACHE=0. */
        static int probe = -1;
        static float pxs[4], pys[4];
        if (probe < 0) {
            const char* e = getenv("GE_VP3D_PROBE");
            probe = 0;
            while (e != NULL && probe < 4 && sscanf(e, "%f,%f", &pxs[probe], &pys[probe]) == 2) {
                probe++;
                e = strchr(e, ';');
                if (e != NULL) e++;
            }
        }
        static unsigned walks;
        static int lastPass;
        if (probe && ge_st.live && ge_walk_pass == 1) {
            if (lastPass != 1) walks++;
            if (walks % 120 == 5) {
                float X[3], Y[3];
                bool ok = true;
                for (int i = 0; i < 3; i++) {
                    if (!(v_arr[i]->w > 0.0f)) ok = false;
                    X[i] = v_arr[i]->x / v_arr[i]->w;
                    Y[i] = v_arr[i]->y / v_arr[i]->w;
                }
                for (int pi = 0; ok && pi < probe; pi++) {
                    const float px = pxs[pi], py = pys[pi];
                    float d0 = (X[1] - X[0]) * (py - Y[0]) - (Y[1] - Y[0]) * (px - X[0]);
                    float d1 = (X[2] - X[1]) * (py - Y[1]) - (Y[2] - Y[1]) * (px - X[1]);
                    float d2 = (X[0] - X[2]) * (py - Y[2]) - (Y[0] - Y[2]) * (px - X[2]);
                    if ((d0 >= 0 && d1 >= 0 && d2 >= 0) || (d0 <= 0 && d1 <= 0 && d2 <= 0)) {
                        const int tile = 0;
                        fprintf(stderr, "vp3dprobe pt=%d walk=%u cls=%d near_k=%.4f w=%.1f/%.1f/%.1f tex=%d origin=%u zbuf=%d mv32=%.1f P23=%.2f P33=%.2f\n",
                                pi, walks, gfx_stereo_class_now(), ge_st.near_k, v1->w, v2->w, v3->w,
                                ge_texnum_of(rdp.loaded_texture[rdp.texture_tile[tile].tmem].addr), ge_flush_origin,
                                (rsp.geometry_mode & G_ZBUFFER) ? 1 : 0,
                                rsp.modelview_matrix_stack_size > 0 ? rsp.modelview_matrix_stack[rsp.modelview_matrix_stack_size - 1][3][2] : 0.0f,
                                rsp.P_matrix[2][3], rsp.P_matrix[3][3]);
                    }
                }
            }
        }
        lastPass = ge_walk_pass;
    }
#endif

    /* deferred-XLU window is controlled ONLY by the explicit DL markers
     * (G_DXLU_NEWVIEW_EXT opens at bgLevelRender, G_DXLU_WORLDEND_EXT
     * flushes+closes before the gun). Render-state heuristics proved
     * unreliable: the gun z-compares (a Z_CMP trigger fires too late and
     * near glass paints over the weapon) and no-z world effects like guard
     * muzzle flashes drop Z_CMP mid-world (fires too early, unsorting the
     * remaining rooms). */

    if ((rsp.extra_geometry_mode & G_NO_CLIPPING_EXT) == 0) {
        const bool reject = gfx_tri_rejected(v1, v2, v3);
        if (reject) {
            // The whole triangle lies outside the visible area
            ge_tris_cliprej++;
            if (ge_dbg_tri_on) ge_dbg_cliprej(v1, v2, v3);
            if (roc_capturing == nullptr) {
                return;
            }
            roc_drop = true;
        }
    }

    if (!roc_drop && (rsp.geometry_mode & G_CULL_BOTH) != 0) {
        /* Only the sign of the projected cross product matters, so evaluate it
         * without the six divides: cross = N / (w1 w2^2 w3) with N the
         * determinant below, hence sign(cross) = sign(N) * sign(w1 w3). The
         * parity flip that follows is applied on top as before. */
        const float cross = gfx_tri_cross(v1, v2, v3);

        switch (rsp.geometry_mode & G_CULL_BOTH) {
            case G_CULL_FRONT:
                if (cross <= 0) {
                    ge_tris_culled++;
                    if (roc_capturing == nullptr) {
                        return;
                    }
                    roc_drop = true;
                    break;
                }
                break;
            case G_CULL_BACK:
                if (cross >= 0) {
                    ge_tris_culled++;
                    if (roc_capturing == nullptr) {
                        return;
                    }
                    roc_drop = true;
                    break;
                }
                break;
            case G_CULL_BOTH:
                // Why is this even an option?
                ge_tris_culled++;
                if (roc_capturing == nullptr) {
                    return;
                }
                roc_drop = true;
                break;
        }
    }
    ge_tris_drawn++;

    { /* GE HW pacing: this triangle's RDP fill at the console's 320x240 (the
       * emitted x carries the port's aspect pin: undone; the visible share of
       * the bounding box stands in for clipping). Rects come through here too
       * (is_rect) and go to their own bucket. */
        const float w1 = v1->w, w2 = v2->w, w3 = v3->w;
        if (!ge_hw_fill_wanted) {
            if (!is_rect && w1 > 0.0f && w2 > 0.0f && w3 > 0.0f) {
                g_PortHwLoad.tris++;
            }
        } else if (w1 > 0.0f && w2 > 0.0f && w3 > 0.0f) {
            const float x1 = v1->x / w1, y1 = v1->y / w1, x2 = v2->x / w2, y2 = v2->y / w2, x3 = v3->x / w3, y3 = v3->y / w3;
            float area = 0.5f * fabsf((x2 - x1) * (y3 - y1) - (y2 - y1) * (x3 - x1));
            const float bx0 = fminf(fminf(x1, x2), x3), bx1 = fmaxf(fmaxf(x1, x2), x3);
            const float by0 = fminf(fminf(y1, y2), y3), by1 = fmaxf(fmaxf(y1, y2), y3);
            const float bb = (bx1 - bx0) * (by1 - by0);
            if (bb > 1e-9f) {
                const float cx0 = fmaxf(bx0, -1.0f), cx1 = fminf(bx1, 1.0f), cy0 = fmaxf(by0, -1.0f), cy1 = fminf(by1, 1.0f);
                const float cb = (cx1 > cx0 && cy1 > cy0) ? (cx1 - cx0) * (cy1 - cy0) : 0.0f;
                area *= cb / bb;
            }
            const float undo = (!fbActive && rsp.aspect_scale != 0.0f) ? gfx_current_dimensions.aspect_ratio / rsp.aspect_scale : 1.0f;
            const uint32_t px = (uint32_t)(area * undo * 19200.0f); /* NDC 2x2 = 320x240 */
            if (is_rect) {
                g_PortHwLoad.fillr += px;
            } else {
                if ((rdp.other_mode_h & (3U << G_MDSFT_CYCLETYPE)) == G_CYC_2CYCLE) g_PortHwLoad.fill2 += px;
                else g_PortHwLoad.fill1 += px;
                if (((rdp.other_mode_l >> 10) & 3u) == 2u) g_PortHwLoad.fillx += px; /* ZMODE_XLU */
                g_PortHwLoad.tris++;
            }
        }
    }

    if (ge_dbg_tri_on) ge_dbg_far(v1, v2, v3);

    if (ge_dbg_tri_on) ge_dbg_ndcprobe(v1, v2, v3);
#if defined(PLATFORM_64BIT)
    } /* !hdg_state_only */
#endif

    if (rdp.viewport_or_scissor_changed) {
        if (memcmp(&rdp.viewport, &rendering_state.viewport, sizeof(rdp.viewport)) != 0) {
            gfx_flush();
            gfx_rapi->set_viewport(rdp.viewport.x, rdp.viewport.y, rdp.viewport.width, rdp.viewport.height);
            rendering_state.viewport = rdp.viewport;
        }
        if (memcmp(&rdp.scissor, &rendering_state.scissor, sizeof(rdp.scissor)) != 0) {
            gfx_flush();
            gfx_rapi->set_scissor(rdp.scissor.x, rdp.scissor.y, rdp.scissor.width, rdp.scissor.height);
            rendering_state.scissor = rdp.scissor;
        }
        rdp.viewport_or_scissor_changed = false;
    }
    if (ge_dec_pull < 0.0f) {
        const char* e = getenv("GE_DEC_PULL");
        ge_dec_pull = e ? (float)atof(e) : 2.0f;
        if (ge_dec_pull < 0.0f) ge_dec_pull = 0.0f;
    }

    /* ---- per-triangle state hoist (ge_state_serial, gfx_tri_hoist) ----
     * The derived state lives in `ts`; the names below are references into it,
     * so a triangle under an unchanged state reads it in place and a recompute
     * writes it in place (nothing in the recompute block leaves early). */
#if defined(PLATFORM_64BIT)
    GeTriHoist hdm_ts_before; /* round 20: verify - the hoist the fast run would have used */
    const bool hdm_ready_before = hdm_verifying && !is_rect && gfx_hdm_fast_ready();
    if (hdm_ready_before) {
        hdm_ts_before = ge_ts;
    }
#endif
    GeTriHoist& ts = ge_ts; /* round 19: file scope, the hdmesh replay reads it */
    const uint32_t ts_fp = gfx_tri_fp(is_rect);
    /* Midas round 22 (R20-3): a slot's change flag counts only when the
     * hoisted combiner samples it - gfx_hdm_fast_ready()'s round 20 test. The
     * recompute imports (and clears) slot i only if comb->used_textures[i], so
     * a one-texture draw after a load into the other slot left that flag set
     * and recomputed every later triangle to the same state; every other
     * input of the hoist is covered by ge_state_serial (tile, load and
     * combine commands bump it). ts.comb is set whenever ts.prg is. */
    const bool ts_recompute = gfx_tri_hoist == 0 || ts.prg == NULL || ts.serial != ge_state_serial || ts.fp != ts_fp
        || (rdp.textures_changed[0] && ts.comb->used_textures[0])
        || (rdp.textures_changed[1] && ts.comb->used_textures[1]);
    bool &depth_test = ts.depth_test, &depth_update = ts.depth_update, &depth_compare = ts.depth_compare,
         &depth_source_prim = ts.depth_source_prim;
    uint16_t& zmode = ts.zmode;
    uint8_t& depth_mode = ts.depth_mode;
    bool &use_alpha = ts.use_alpha, &use_fog = ts.use_fog, &use_pixfog = ts.use_pixfog,
         &use_grayscale = ts.use_grayscale, &use_modulate = ts.use_modulate;
    ColorCombiner*& comb = ts.comb;
    uint32_t& tm = ts.tm;
    uint32_t (&tex_width)[2] = ts.tex_width, (&tex_height)[2] = ts.tex_height;
    uint32_t (&tex_width2)[2] = ts.tex_width2, (&tex_height2)[2] = ts.tex_height2;
    struct ShaderProgram*& prg = ts.prg;
    uint8_t& num_inputs = ts.num_inputs;
    bool (&used_textures)[2] = ts.used_textures;
    struct GfxClipParameters& clip_parameters = ts.clip_parameters;
    bool& dec_pull = ts.dec_pull;
    float& dec_pull_b = ts.dec_pull_b;
    if (ts_recompute) {
    depth_test = ((rsp.geometry_mode & G_ZBUFFER) == G_ZBUFFER || (rdp.other_mode_l & G_ZS_PRIM) == G_ZS_PRIM) &&
                      ((rdp.other_mode_h & G_CYC_1CYCLE) == G_CYC_1CYCLE || (rdp.other_mode_h & G_CYC_2CYCLE) == G_CYC_2CYCLE);
    depth_update = (rdp.other_mode_l & Z_UPD) == Z_UPD;
    depth_compare = (rdp.other_mode_l & Z_CMP) == Z_CMP;
    depth_source_prim = (rdp.other_mode_l & G_ZS_PRIM) == G_ZS_PRIM /* && gDP.primDepth.z == 1.0f */;
    zmode = rdp.other_mode_l & ZMODE_DEC;
    if (s_DrawingRect && s_RectDepthOn) {   /* G_RECTDEPTH_EXT: tested, never written */
        depth_test = true;
        depth_update = false;
        depth_compare = true;
        depth_source_prim = true;   /* LEQUAL */
        zmode = ZMODE_OPA;
    }
    if (s_XrayOn) {   /* G_XRAY_EXT: tested GREATER, never written */
        depth_test = true;
        depth_update = false;
        depth_compare = true;
        depth_source_prim = false;
        zmode = GFX_ZMODE_XRAY;
    }
    depth_mode = (depth_test ? 1 : 0) | (depth_update ? 2 : 0) | (depth_compare ? 4 : 0) | (depth_source_prim ? 8 : 0) | (zmode >> 6);

    if (depth_mode != rendering_state.depth_mode) {
        gfx_flush();
        gfx_rapi->set_depth_mode(depth_test, depth_update, depth_compare, depth_source_prim, zmode);
        rendering_state.depth_mode = depth_mode;
    }


    uint64_t cc_options = 0;
    use_alpha =
        (rdp.other_mode_l & (3 << 20)) == (G_BL_CLR_MEM << 20) && (rdp.other_mode_l & (3 << 16)) == (G_BL_1MA << 16);
    use_fog = ((rdp.other_mode_l >> 30) == G_BL_CLR_FOG) || ((rdp.other_mode_l >> 26) == G_BL_A_FOG);
    /* GE per-pixel fog applies only to G_FOG draws, whose fog curve the
     * fragment can recompute; prop draws carry a CPU-made constant alpha that
     * must be left alone. GE_NOPIXFOG=1 uses vertex fog instead. */
    static int s_NoPixFog = -1;
    if (s_NoPixFog < 0) {
        const char* e = getenv("GE_NOPIXFOG");
        s_NoPixFog = (e != NULL && e[0] != '0') ? 1 : 0;
    }
    use_pixfog = use_fog && !s_NoPixFog && !fbActive && !ge_sky_tri_active &&
                            (rsp.geometry_mode & G_FOG) != 0;

    if (ge_dbg_tri_on) ge_dbg_fogcov(use_fog);
    const bool texture_edge = (rdp.other_mode_l & CVG_X_ALPHA) == CVG_X_ALPHA;
    const bool use_noise = (rdp.other_mode_l & (3U << G_MDSFT_ALPHACOMPARE)) == G_AC_DITHER;
    const bool use_2cyc = (rdp.other_mode_h & (3U << G_MDSFT_CYCLETYPE)) == G_CYC_2CYCLE;
    const bool alpha_threshold = (rdp.other_mode_l & (3U << G_MDSFT_ALPHACOMPARE)) == G_AC_THRESHOLD;
    const bool invisible = (rdp.other_mode_l & (3 << 24)) == (G_BL_0 << 24) && (rdp.other_mode_l & (3 << 20)) == (G_BL_CLR_MEM << 20);
    use_grayscale = rdp.grayscale;
    use_modulate = use_alpha && (rsp.extra_geometry_mode & G_MODULATE_EXT) != 0;
    const bool use_blur = (rdp.other_mode_h & (3U << G_MDSFT_TEXTFILT)) == G_TF_BLUR_EXT;

    if (texture_edge) {
        use_alpha = true;
    }

    /* GE: ALPHA_CVG_SEL without CVG_X_ALPHA makes the blender alpha coverage
     * (see gfx_opengl.cpp), which matters when the A mux is A_IN and we would
     * otherwise alpha-blend. GE_NOCVGSEL=1 blends by combiner alpha instead. */
    static int s_NoCvgSel = -1;
    portEnvSet("GE_NOCVGSEL", &s_NoCvgSel);
    const bool alpha_cvg_sel = use_alpha && !texture_edge && !s_NoCvgSel &&
                               (rdp.other_mode_l & ALPHA_CVG_SEL) != 0 &&
                               ((rdp.other_mode_l >> 24) & 3) == G_BL_A_IN;
    if (ge_dbg_tri_on) ge_dbg_light_cvgsel(use_alpha, texture_edge, alpha_cvg_sel, v1);

    if (use_alpha) {
        cc_options |= (uint64_t)SHADER_OPT_ALPHA;
    }
    if (use_fog) {
        cc_options |= (uint64_t)SHADER_OPT_FOG;
    }
    if (texture_edge) {
        cc_options |= (uint64_t)SHADER_OPT_TEXTURE_EDGE;
    }
    if (use_noise) {
        cc_options |= (uint64_t)SHADER_OPT_NOISE;
    }
    if (use_2cyc) {
        cc_options |= (uint64_t)SHADER_OPT_2CYC;
    }
    if (alpha_threshold) {
        cc_options |= (uint64_t)SHADER_OPT_ALPHA_THRESHOLD;
    }
    if (invisible) {
        cc_options |= (uint64_t)SHADER_OPT_INVISIBLE;
    }
    if (use_grayscale) {
        cc_options |= (uint64_t)SHADER_OPT_GRAYSCALE;
    }
    if (use_blur) {
        cc_options |= (uint64_t)SHADER_OPT_BLUR;
    }
    if (alpha_cvg_sel) {
        cc_options |= (uint64_t)SHADER_OPT_ALPHA_CVG_SEL;
    }
    /* GE solid-core XLU (gfx_dxlu.inl): every draw the deferred pass can
     * capture gets the alpha-window shader, so the pass can split it into its
     * opaque texels and its soft remainder. Not keyed on the capture window:
     * an overlay draw under the same mode shares the program and keeps the
     * whole window (-1, 2). */
    ts.xlu_cut = use_alpha && depth_test && depth_compare && !depth_update
        && (gfx_dxlu_core_enabled() || gfx_dxlu_core_direct() != 0);
    if (ts.xlu_cut) {
        cc_options |= (uint64_t)SHADER_OPT_GE_XLU_CUT;
    }
    if (ge_sky_tri_active && ge_sky_persw_active) {
        /* Persw cells have real W, so the GPU would perspective-correct the
         * shade too and the fade-to-fog would collapse into flat-then-snap
         * bands per cell. The RDP interpolates shade screen-linearly, so ask
         * the GL backend for noperspective colour varyings. */
        cc_options |= (uint64_t)SHADER_OPT_NOPERSP_SHADE;
    }
    if (ge_sky_tri_active && ge_sky_pixdiv_active) {
        cc_options |= (uint64_t)SHADER_OPT_GE_SKY_PIXDIV;
    }
    if (ge_sky_tri_active) {
        /* RGBA5551 truncation for the sky/water draws: the RDP writes into a
         * 16-bit framebuffer, which truncates 8-bit colour to 5 bits, so the
         * faint near-horizon cloud gradient (under 8/255) collapses to the sky
         * colour on hardware. This quantises the sky output the same way; it is
         * opt-in via GE_SKY_RGB5=1 because truncation without the RDP's dither
         * bands bright skies. */
        static int rgb5 = -1;
        if (rgb5 < 0) {
            const char* e = getenv("GE_SKY_RGB5");
            rgb5 = (e != NULL && e[0] != '0') ? 1 : 0; /* opt-in: truncation without the RDP's dither bands bright skies */
        }
        if (rgb5) {
            cc_options |= (uint64_t)SHADER_OPT_SKY_RGB5;
        }
    }
    if (!use_fog && !ge_sky_tri_active && !fbActive && !ge_xray_far() &&
        (rsp.extra_geometry_mode & G_NO_CLIPPING_EXT) == 0 && gfx_ge_farclip_mode() != 0) {
        /* Far clip for fogless draws: the all-out reject above cannot touch a
         * triangle that spans the far plane, whose beyond-far part would
         * rasterise depth-clamped and visibly pale without fog in the blender.
         * The console clips such geometry at the far plane, so this emulates it
         * with a fragment discard where clip z > w; fog-blended draws never
         * take this option, and it is a no-op for 2D. */
        cc_options |= (uint64_t)SHADER_OPT_GE_FARCLIP;
    }
    if (use_pixfog) {
        cc_options |= (uint64_t)SHADER_OPT_GE_PIXFOG;
    }

    if (ge_dbg_tri_on) ge_dbg_light_tri(use_alpha, texture_edge, alpha_threshold, use_fog, use_noise, use_2cyc, v1, v2, v3);
    // If we are not using alpha, clear the alpha components of the combiner as they have no effect
    if (!use_alpha) {
        cc_options &= ~((0xfff << 16) | ((uint64_t)0xfff << 44));
    }

    ColorCombinerKey key;
    key.combine_mode = rdp.combine_mode;
    key.options = cc_options;

    comb = gfx_lookup_or_create_color_combiner(key);

    tm = 0;

    for (int i = 0; i < 2; i++) {
        // TODO: fix this; for now just ignore smaller mips
        const uint32_t tile = rdp.first_tile_index + gfx_lod_tile_offset(i);
        if (comb->used_textures[i]) {
            if (ge_texlog_now()) {
                fprintf(stderr, "texlog: BIND cc=%016llx primm=%u priml=%u i=%d tile=%u fmt=%u siz=%u tmem=%u line=%u h=%u addr=%p changed=%d palsum=%08x lod=%d det=%d lut=%u\n",
                        (unsigned long long) rdp.combine_mode, (unsigned) rdp.prim_min_level, (unsigned) rdp.prim_lod_fraction,
                        i, tile, rdp.texture_tile[tile].fmt, rdp.texture_tile[tile].siz,
                        rdp.texture_tile[tile].tmem, rdp.texture_tile[tile].line_size_bytes,
                        rdp.texture_tile[tile].height,
                        rdp.loaded_texture[rdp.texture_tile[tile].tmem].addr,
                        rdp.textures_changed[i] ? 1 : 0, rdp.palette_sum,
                        rdp.tex_lod ? 1 : 0, rdp.tex_detail ? 1 : 0,
                        rdp.palette_fmt >> G_MDSFT_TEXTLUT);
            }
            if (rdp.textures_changed[i]) {
                import_texture(i, tile); /* flushes itself, only when the binding really changes */
                rdp.textures_changed[i] = false;
            }

            uint8_t cms = rdp.texture_tile[tile].cms;
            uint8_t cmt = rdp.texture_tile[tile].cmt;

            uint32_t tex_size_bytes = rdp.loaded_texture[rdp.texture_tile[tile].tmem].orig_size_bytes;
            uint32_t line_size = rdp.texture_tile[tile].line_size_bytes;

            if (line_size == 0) {
                line_size = 1;
            }

            tex_height[i] = tex_size_bytes / line_size;
            switch (rdp.texture_tile[tile].siz) {
                case G_IM_SIZ_4b:
                    line_size <<= 1;
                    break;
                case G_IM_SIZ_8b:
                    break;
                case G_IM_SIZ_16b:
                    line_size /= G_IM_SIZ_16b_LINE_BYTES;
                    break;
                case G_IM_SIZ_32b:
                    line_size /= G_IM_SIZ_32b_LINE_BYTES; // this is 2!
                    tex_height[i] /= 2;
                    break;
            }
            tex_width[i] = line_size;

            /* GE narrow tiles: match ge_upload_masked - a wrap mask narrower
             * than the decoded image is the texture's real size */
            if (ge_maskcrop_enabled()) {
                if (rdp.texture_tile[tile].masks != 0 && (1u << rdp.texture_tile[tile].masks) < tex_width[i]) {
                    tex_width[i] = 1u << rdp.texture_tile[tile].masks;
                }
                if (rdp.texture_tile[tile].maskt != 0 && (1u << rdp.texture_tile[tile].maskt) < tex_height[i]) {
                    tex_height[i] = 1u << rdp.texture_tile[tile].maskt;
                }
            }

            /* mask-wrapped tiles, any format: ge_upload_masked rebuilt the
             * texture at mask size (Dam's water) - the UVs must match */
            if (ge_maskwrap_tile(tile, tex_width[i])) {
                tex_width[i] = 1u << rdp.texture_tile[tile].masks;
                tex_height[i] = 1u << rdp.texture_tile[tile].maskt;
            }

            /* mask-driven RGBA16 tiles (GE water): the importer rebuilt the
             * texture at mask dimensions via TMEM addressing - the UV
             * normalization must match (see import_texture_rgba16). */
            if (rdp.texture_tile[tile].fmt == G_IM_FMT_RGBA &&
                rdp.texture_tile[tile].siz == G_IM_SIZ_16b &&
                rdp.texture_tile[tile].masks != 0 && rdp.texture_tile[tile].maskt != 0 &&
                (2u << rdp.texture_tile[tile].masks) != rdp.texture_tile[tile].line_size_bytes) {
                tex_width[i] = 1u << rdp.texture_tile[tile].masks;
                tex_height[i] = 1u << rdp.texture_tile[tile].maskt;
            }

            tex_width2[i] = (rdp.texture_tile[tile].lrs - rdp.texture_tile[tile].uls + 4) / 4;
            tex_height2[i] = (rdp.texture_tile[tile].lrt - rdp.texture_tile[tile].ult + 4) / 4;

            uint32_t tex_width1 = tex_width[i] << (cms & G_TX_MIRROR);
            uint32_t tex_height1 = tex_height[i] << (cmt & G_TX_MIRROR);

            if ((cms & G_TX_CLAMP) && ((cms & G_TX_MIRROR) || tex_width1 != tex_width2[i])) {
                tm |= 1 << 2 * i;
                cms &= ~G_TX_CLAMP;
            }
            if ((cmt & G_TX_CLAMP) && ((cmt & G_TX_MIRROR) || tex_height1 != tex_height2[i])) {
                tm |= 1 << (2 * i + 1);
                cmt &= ~G_TX_CLAMP;
            }

            /* A 2D rect whose UVs stay inside one tile is clamped to edge even
             * if declared G_TX_WRAP, since scaled sampling would otherwise pull
             * in the opposite edge as a stray line. GE_NORECTCLAMP=1 turns it
             * off. */
            if (s_DrawingRect && s_RectUvValid) {
                static int rectclamp = -1;
                if (rectclamp < 0) {
                    rectclamp = getenv("GE_NORECTCLAMP") == NULL;
                }
                if (ge_dbg_tri_on) ge_dbg_rectclamp(i, tile, tex_width, tex_height, cms, cmt);
                if (rectclamp) {
                    const int32_t s_ofs = (int32_t) rdp.texture_tile[tile].uls * 8; /* U10.2 -> S10.5 */
                    const int32_t t_ofs = (int32_t) rdp.texture_tile[tile].ult * 8;
                    /* One texel of slack is needed: a scaled sprite's span (uls
                     * + dsdx * width, dsdx in S5.10) never lands exactly on the
                     * texture end, and the overshoot is column 0 again under
                     * G_TX_WRAP. Anything that tiles on purpose overshoots by
                     * far more than a texel. */
                    if (s_RectUvS0 - s_ofs >= -32 && s_RectUvS1 - s_ofs <= (int32_t) tex_width[i] * 32 + 32) {
                        cms = G_TX_CLAMP;
                    }
                    if (s_RectUvT0 - t_ofs >= -32 && s_RectUvT1 - t_ofs <= (int32_t) tex_height[i] * 32 + 32) {
                        cmt = G_TX_CLAMP;
                    }
                }
                if (s_RectGlyphBorder) {
                    /* a grown font glyph: transparent outside the texture, and
                     * no in-shader clamp pulling the UVs back inside it */
                    cms = GE_TX_BORDER;
                    cmt = GE_TX_BORDER;
                    tm &= ~(3u << (2 * i));
                }
                if (s_RectFontGlyph) {   /* its margin is clear: clamp to it */
                    cms = G_TX_CLAMP;
                    cmt = G_TX_CLAMP;
                    tm &= ~(3u << (2 * i));
                }
            }


            if (rendering_state.textures[i]) {
                bool linear_filter = (rdp.other_mode_h & (3U << G_MDSFT_TEXTFILT)) != G_TF_POINT;
                if (s_DrawingRect && !gfx_ge_mirror_pillars) {
                    /* filter_2d owns the whole 2D layer: 1 smooths every 2D
                     * draw, 0 keeps every one crisp, regardless of the game's
                     * per-draw request. The exception is the death / gunbarrel
                     * blood, the only textured rects drawn inside
                     * G_MIRRORPILLAR_EXT; they skip this and follow the texture
                     * filter setting (point, bilinear or 3-point) via the 3D
                     * path below. */
                    linear_filter = gfx_filter_2d != 0;
#if defined(PLATFORM_64BIT)
                    if (s_GeTextGlyphs) {
                        /* round 43 (doc 60): the release's glyph is a fine
                         * picture, bilinear always; the ROM's own glyph,
                         * not upscaled, keeps its texels (point, 0x). A
                         * pack's glyph picture follows filter_2d as before. */
                        const TextureCacheValue& tv = rendering_state.textures[i]->second;
                        if (tv.hd_glyph) {
                            linear_filter = ge_xbla_glyph_linear();
                        } else if (tv.upscale == 0 && !tv.replaced && !ge_up2d_glyphs_on()) {
                            linear_filter = false;
                        }
                    }
#endif
                }
                if (s_RectFontGlyph) {
                    /* the player's font: smooth in every filter mode. Three-point
                     * fetches single level-0 texels, which put dots along the edges
                     * of these minified pictures (Murk 2026-12-22), so it is told
                     * "not linear" and the sampler is set smooth instead. */
                    linear_filter = false;
                }
                /* GE N64 mipmaps: when the game asked for per-pixel LOD over a
                 * mip chain (G_TL_LOD), use GL's own chain on the level-0
                 * upload so minification stops aliasing. Texrects and the sky
                 * keep their own sampling; this is part of the sampler latch so
                 * one texture can flip between a lod and a plain draw. */
                /* gfx_mipmaps: 1 = only draws that asked (rdp.tex_lod), 2 =
                 * every textured draw, except alpha cut-outs that did not ask
                 * for LOD (mipmapping averages alpha and would make distant
                 * fences solid or vanish). 2D rects and the sky keep their own
                 * sampling either way. */
                /* ... and, with the solid-core split on, the cut-out masks drawn
                 * under a translucent mode (a railing, a girder): the split
                 * cuts them at alpha 0.5, which only means "the mask's edge"
                 * while the alpha is the mask's, not a chain's average. */
                const bool xlu_mask = ts.xlu_cut && gfx_dxlu_core_edge() != 0
                                      && (rendering_state.textures[i]->second.alpha_class & 11) == 11;
                const bool hd_tex = false;
                const bool mip_filter = s_RectFontGlyph || hd_tex   /* 8 texels per cart texel: small text minifies */
                                        || (!s_DrawingRect && !ge_sky_tri_active && gfx_mipmaps != 0
                                            && (rdp.tex_lod || (gfx_mipmaps >= 2 && !texture_edge && !xlu_mask)));
                if (ge_dbg_tri_on) ge_dbg_xhair(i, linear_filter, mip_filter, tex_width, tex_height, comb, depth_mode, tm);
#if defined(PLATFORM_64BIT)
                if (rendering_state.textures[i]->second.resident >= 0) {
                    /* round 18 (D-316): a resident picture's sampler state is the texture's */
                    gfx_resident_sampler(i, rendering_state.textures[i]->second, linear_filter, mip_filter, cms, cmt);
                } else
#endif
                if (linear_filter != rendering_state.textures[i]->second.linear_filter ||
                    mip_filter != rendering_state.textures[i]->second.mip_filter ||
                    cms != rendering_state.textures[i]->second.cms || cmt != rendering_state.textures[i]->second.cmt) {
                    gfx_flush();
                    gfx_sampler_smooth = s_RectFontGlyph || hd_tex;
                    gfx_rapi->set_sampler_parameters(i, linear_filter, cms, cmt, mip_filter);
                    gfx_sampler_smooth = false;
                    rendering_state.textures[i]->second.linear_filter = linear_filter;
                    rendering_state.textures[i]->second.mip_filter = mip_filter;
                    rendering_state.textures[i]->second.cms = cms;
                    rendering_state.textures[i]->second.cmt = cmt;
                }
            }
        }
    }

    prg = comb->prg[tm];
    if (prg == NULL) {
        comb->prg[tm] = prg =
            gfx_lookup_or_create_shader_program(comb->shader_id0, comb->shader_id1 | (tm * SHADER_OPT_TEXEL0_CLAMP_S));
    }
    if (prg != rendering_state.shader_program) {
        gfx_flush();
        gfx_rapi->unload_shader(rendering_state.shader_program);
        gfx_rapi->load_shader(prg);
        rendering_state.shader_program = prg;
    }
    if (use_alpha != rendering_state.alpha_blend || use_modulate != rendering_state.modulate) {
        gfx_flush();
        gfx_rapi->set_use_alpha(use_alpha, use_modulate);
        rendering_state.alpha_blend = use_alpha;
        rendering_state.modulate = use_modulate;
    }
    gfx_rapi->shader_get_info(prg, &num_inputs, used_textures);

    clip_parameters = gfx_rapi->get_clip_parameters();

    if (ge_dbg_tri_on) ge_dbg_textrace(use_alpha, texture_edge, use_fog, v1, v2, v3);

    /* GE enhancement: ZMODE_DEC decals sit slightly off the wall, a gap no
     * constant glPolygonOffset covers, so each decal vertex is pulled toward
     * the eye by a fixed world distance (GE_DEC_PULL=d, default 2, 0 = off). */
    /* GE's projection matrix includes the view, so P[3][2] varies with the
     * camera; the pull needs the pure projection term b, recovered from the
     * z and w columns via z = a*w + b. The pull applies only when the
     * projection is perspective (b < 0). */
    dec_pull_b = 0.0f;
    dec_pull = zmode == ZMODE_DEC && depth_test && depth_compare;
    if (dec_pull) {
        const float (*P)[4] = rsp.P_matrix;
        const float ww = P[0][3] * P[0][3] + P[1][3] * P[1][3] + P[2][3] * P[2][3];
        if (ww > 1e-12f) {
            const float a = (P[0][2] * P[0][3] + P[1][2] * P[1][3] + P[2][2] * P[2][3]) / ww;
            dec_pull_b = P[3][2] - a * P[3][3];
        }
        /* the GL backend's decal clip pushes by the same term
         * (gfx_opengl_draw_triangles); b >= 0 (not perspective) turns it off */
        gfx_rapi->set_decal_params(dec_pull_b, ge_dec_pull);
        dec_pull = ge_dec_pull > 0.0f && dec_pull_b < 0.0f;
    }
    /* the per-texture UV constants (the two reciprocals were the triangle's
     * only divides left); after the import above, which they depend on */
    for (int t = 0; t < 2; t++) {
        if (!used_textures[t]) {
            continue;
        }
        // TODO: fix this; for now just ignore smaller mips
        const uint32_t tile = gfx_lod_tile_offset(t);
        const auto& tt = rdp.texture_tile[rdp.first_tile_index + tile];
        float su = 1.0f / 32.0f, sv = 1.0f / 32.0f;
        if (tt.shifts != 0) {
            if (tt.shifts <= 10) su /= (float)(1 << tt.shifts); else su *= (float)(1 << (16 - tt.shifts));
        }
        if (tt.shiftt != 0) {
            if (tt.shiftt <= 10) sv /= (float)(1 << tt.shiftt); else sv *= (float)(1 << (16 - tt.shiftt));
        }
        ts.tc_su[t] = su;
        ts.tc_sv[t] = sv;
        ts.tc_bu[t] = tt.uls / 4.0f;
        ts.tc_bv[t] = tt.ult / 4.0f;
#if defined(PLATFORM_64BIT)
        /* round 12 (donor 523fa05a, its gfx_sp_tri1 `u -= uls / 4 + ofs_s`):
         * G_SETTILEOFFSET_EXT moves the tile origin; 0 unless a Bean scroll
         * slot set it. Hoisted since 1.1.0, so the opcode and the SETTILE
         * that clears an offset both bump ge_state_serial. */
        ts.tc_bu[t] += tt.ofs_s;
        ts.tc_bv[t] += tt.ofs_t;
#endif
        ts.tc_p[t] = 1.0f;
        ts.tc_c[t] = 0.0f;
        if (!is_rect) {
            if (!(rdp.other_mode_h & G_TP_PERSP)) {
                ts.tc_p[t] = 0.5f;
            }
            if ((rdp.other_mode_h & (3U << G_MDSFT_TEXTFILT)) != G_TF_POINT) {
                ts.tc_c[t] = 0.5f; // Linear filter adds 0.5f to the coordinates
            }
#if defined(PLATFORM_64BIT)
            /* round 11: not for a Tier C Bean picture (exact_uv, donor round C1:
             * its UVs are texel centres already) */
            if (rendering_state.textures[t] && rendering_state.textures[t]->second.exact_uv) {
                ts.tc_c[t] = 0.0f;
            }
#endif
        }
        ts.tc_iw[t] = 1.0f / (float)tex_width[t];
        ts.tc_ih[t] = 1.0f / (float)tex_height[t];
        ts.tc_clamps[t] = (tm & (1 << 2 * t)) != 0;
        ts.tc_clampt[t] = (tm & (1 << (2 * t + 1))) != 0;
        ts.tc_cs[t] = ((float)tex_width2[t] - 0.5f) * ts.tc_iw[t];
        ts.tc_ct[t] = ((float)tex_height2[t] - 0.5f) * ts.tc_ih[t];
    }
    /* ---- the derived state now stands for the next triangles ---- */
    ts.serial = ge_state_serial;
    ts.fp = ts_fp;
    } /* ts_recompute */
#if defined(PLATFORM_64BIT)
    if (hdm_verifying) {
        hdm_ver_recomp += hdm_ready_before && ts_recompute; /* round 20: the interpreter recomputed what the fast run kept */
        hdm_verify_hoist(hdm_ready_before ? hdm_ts_before : ge_ts);
    }
    if (hdg_state_only) {
        return; /* round 29: ge_ts and the GL state are this draw's; the caller draws */
    }
#endif
    const bool dxlu_capture = gfx_dxlu_enabled() && !dxlu_closed
        && use_alpha && depth_test && depth_compare && !depth_update
        && dxlu_num_tris < DXLU_MAX_TRIS && dxlu_num_states < DXLU_MAX_STATES;
    const uint32_t dxlu_start = buf_vbo_len;

    if (ge_dbg_tri_on) ge_dbg_dectrace(zmode, dec_pull, dec_pull_b, depth_update, v_arr);
    const uint32_t roc_vstart = buf_vbo_len;
    int roc_fog_ofs = -1, roc_pixfog_ofs = -1;
    /* the UV constants, hoisted with the derived state */
    const float (&tc_su)[2] = ts.tc_su, (&tc_sv)[2] = ts.tc_sv, (&tc_bu)[2] = ts.tc_bu, (&tc_bv)[2] = ts.tc_bv;
    const float (&tc_p)[2] = ts.tc_p, (&tc_c)[2] = ts.tc_c, (&tc_iw)[2] = ts.tc_iw, (&tc_ih)[2] = ts.tc_ih;
    const float (&tc_cs)[2] = ts.tc_cs, (&tc_ct)[2] = ts.tc_ct;
    const bool (&tc_clamps)[2] = ts.tc_clamps, (&tc_clampt)[2] = ts.tc_clampt;
#include "gfx_tri_consts.inl" /* round 19: shared with gfx_hdm_fast_run and gfx_hdmesh */
#include "gfx_tri_emit.inl"

    /* the class is asked of every triangle the pass could capture - and, for
     * the direct cut-outs (gfx_dxlu_core_direct), of the same draws when the
     * sorter is off or full: a direct cut-out needs nothing of it */
    const bool xlu_direct = !dxlu_capture && gfx_dxlu_core_direct() != 0 && !dxlu_closed
        && use_alpha && depth_test && depth_compare && !depth_update;
    ge_tri_core_ok = (dxlu_capture || xlu_direct) && gfx_dxlu_core_ok(zmode, use_modulate, ts.xlu_cut);
    ge_tri_core_cls = ge_tri_core_ok ? 1 : 0;
    if (ge_tri_core_ok && gfx_dxlu_core_edge() != 0) {
        /* CUT-OUT CLASS: nothing but the texture can lower this triangle's
         * alpha, and the texture is a mask (ge_upload_note_alpha) sampled
         * without a mip chain - its in-between alpha is an edge ramp, never
         * real translucency (glass, water and fades all fail here). Only the
         * inputs the ALPHA combiner reads count: GE leaves a stale prim alpha
         * of 0 on most world draws. 2 = a cut-out outright; +1 = as long as
         * prim alpha stays 255, +2 = as long as env alpha does (true now; a
         * retained list asks again at each replay, roc_xlu_enqueue). */
        bool mask = false, soft = false;
        int uses_pe = 0;
        for (int j = 0; j < num_inputs && j < 7 && !soft; j++) {
            switch (comb->shader_input_mapping[1][j]) {
                case 0:
                    break;
                case G_CCMUX_PRIMITIVE:
                    uses_pe |= 1;
                    soft = rdp.prim_color.a != 255;
                    break;
                case G_CCMUX_ENVIRONMENT:
                    uses_pe |= 2;
                    soft = rdp.env_color.a != 255;
                    break;
                case G_CCMUX_SHADE:
                    soft = v_arr[0]->color.a != 255 || v_arr[1]->color.a != 255 || v_arr[2]->color.a != 255;
                    break;
                case G_CCMUX_LOD_FRACTION:
                case G_ACMUX_PRIM_LOD_FRAC:
                    /* the world's mip blend, (TEXEL1 - TEXEL0) * lod + TEXEL0:
                     * a blend of two masks is a mask. Any other use is a fade. */
                    soft = !ge_alpha_lod_is_lerp(comb, j);
                    break;
                default: /* anything else: not provably opaque */
                    soft = true;
                    break;
            }
        }
        for (int t = 0; t < 2; t++) {
            if (used_textures[t]) {
                const TextureCacheNode* node = rendering_state.textures[t];
                if (node == NULL || (node->second.alpha_class & 9) != 9 || node->second.mip_filter) {
                    soft = true;
                } else {
                    mask = true;
                }
            }
        }
        if (mask && !soft) {
            ge_tri_core_cls = 2 + uses_pe;
        }
    }
    {   /* GE_XLU_CORE_CENSUS=1 (diag): one line per texture a captured core triangle samples -
         * its alpha make-up and why the triangle is or is not a cut-out */
        static int census = -1;
        if (census < 0) { const char* e = getenv("GE_XLU_CORE_CENSUS"); census = (e && e[0] != '0') ? 1 : 0; }
        if (census && ge_tri_core_ok) {
            static uint32_t seen[128];
            static uint32_t nseen;
            const TextureCacheNode* node = used_textures[0] ? rendering_state.textures[0] : NULL;
            const uint32_t id = node ? node->second.texture_id : 0xFFFFFFFFu;
            uint32_t k;
            for (k = 0; k < nseen; k++) if (seen[k] == id) break;
            if (k == nseen && nseen < 128) {
                seen[nseen++] = id;
                fprintf(stderr, "xlucensus: tex %u class=%u inner=%u%% mip=%d fmt=%u siz=%u va=%u,%u,%u prim.a=%u env.a=%u oml=%08x -> cls %d\n",
                        (unsigned)id, node ? node->second.alpha_class : 0u, node ? node->second.alpha_mid : 0u,
                        node ? (int)node->second.mip_filter : -1,
                        (unsigned)rdp.texture_tile[rdp.first_tile_index].fmt, (unsigned)rdp.texture_tile[rdp.first_tile_index].siz,
                        v_arr[0]->color.a, v_arr[1]->color.a, v_arr[2]->color.a, rdp.prim_color.a, rdp.env_color.a,
                        (unsigned)rdp.other_mode_l, ge_tri_core_cls);
            }
        }
    }
    if (roc_capturing != nullptr && !roc_capture_bad) {
        if (is_rect) {
            roc_capture_bad = true;
            roc_capture_bad_why = "rect in the list";
        } else if (dxlu_capture && !gfx_xbox_xlu_retained) {
            roc_capture_passthrough(roc_cur_cmd); /* stays on the interpreter, the list is walked */
        } else {
            roc_record_tri(prg, comb, num_inputs, use_alpha, use_modulate, depth_test, depth_update, depth_compare, depth_source_prim,
                           zmode, depth_mode, used_textures, roc_vstart, roc_fog_ofs, roc_pixfog_ofs,
                           clip_parameters.invert_y, clip_parameters.z_is_from_0_to_1,
                           dec_pull, dec_pull_b, ge_dec_pull, v_arr, dxlu_capture);
        }
    }
    if (roc_drop) {
        buf_vbo_len = roc_vstart; /* recorded above; not drawn this frame */
        return;
    }

    /* DIRECT CUT-OUT (gfx_dxlu_core_direct 2): never captured - it stays in
     * the batch as alpha-tested, depth-written geometry (the direct regime) */
    const bool direct_tri = ge_tri_core_cls >= 2 && gfx_dxlu_core_direct() == 2 && gfx_dxlu_direct_now();
    if (direct_tri != ge_direct_on) {
        /* the regime changes with this triangle: what is pending draws first */
        float tri[BUF_VBO_TRI_FLOATS_MAX];
        const uint32_t nf = buf_vbo_len - dxlu_start;
        memcpy(tri, buf_vbo + dxlu_start, nf * sizeof(float));
        buf_vbo_len = dxlu_start;
        gfx_flush(); /* ends the regime if it was on */
        if (direct_tri) {
            gfx_direct_begin(depth_test, depth_compare, depth_source_prim, zmode, use_alpha, use_modulate);
        }
        memcpy(buf_vbo, tri, nf * sizeof(float));
        buf_vbo_len = nf;
    }
    if (direct_tri) {
        dxlu_stat_direct_tris++;
        gfx_buf_tri_done();
        return;
    }

    if (dxlu_capture) {
        const uint32_t nf = buf_vbo_len - dxlu_start;
        if (nf <= 3 * DXLU_MAX_VERT_FLOATS && dxlu_vbo_len + nf <= DXLU_MAX_FLOATS) {
            const uint32_t stride = nf / 3;
            struct DXluState s;
            memset(&s, 0, sizeof(s)); /* zero padding so memcmp dedup is sound */
            s.prg = prg;
            s.use_alpha = use_alpha;
            s.use_modulate = use_modulate;
            s.depth_test = depth_test;
            s.depth_update = depth_update;
            s.depth_compare = depth_compare;
            s.depth_source_prim = depth_source_prim;
            s.zmode = zmode;
            s.depth_mode_enc = depth_mode;
            s.viewport = rendering_state.viewport;
            s.scissor = rendering_state.scissor;
            s.core_ok = (uint8_t)(ge_tri_core_cls > 2 ? 2 : ge_tri_core_cls);
            for (int t = 0; t < 2; t++) {
                if (used_textures[t] && rendering_state.textures[t] != NULL) {
                    s.tex_used[t] = true;
                    s.tex_id[t] = rendering_state.textures[t]->second.texture_id;
                    s.tex_linear[t] = rendering_state.textures[t]->second.linear_filter;
                    s.tex_mip[t] = rendering_state.textures[t]->second.mip_filter;
                    s.tex_cms[t] = rendering_state.textures[t]->second.cms;
                    s.tex_cmt[t] = rendering_state.textures[t]->second.cmt;
                }
            }

            uint32_t si;
            if (dxlu_num_states > 0
                && memcmp(&dxlu_states[dxlu_num_states - 1], &s, sizeof(s)) == 0) {
                si = dxlu_num_states - 1;
            } else {
                si = dxlu_num_states++;
                dxlu_states[si] = s;
            }

            {
                struct DXluTri* dt = &dxlu_tris[dxlu_num_tris];
                bool eye_ok = true;
                float w0 = gfx_dxlu_vertex_dist(buf_vbo + dxlu_start, dt->e, &eye_ok);
                float w1 = gfx_dxlu_vertex_dist(buf_vbo + dxlu_start + stride, dt->e + 3, &eye_ok);
                float w2 = gfx_dxlu_vertex_dist(buf_vbo + dxlu_start + 2 * stride, dt->e + 6, &eye_ok);
                float key = w0 > w1 ? w0 : w1;
                if (w2 > key) {
                    key = w2;
                }
                dt->maxd = key;
                dt->mind = w0 < w1 ? w0 : w1;
                if (w2 < dt->mind) {
                    dt->mind = w2;
                }
                dt->bb[0] = dt->bb[2] = 1e30f;
                dt->bb[1] = dt->bb[3] = -1e30f;
                for (int k = 0; k < 3; k++) {
                    const float* p = buf_vbo + dxlu_start + k * stride;
                    if (p[3] <= 1e-6f) {
                        /* behind/at the eye: no screen position - cover all */
                        dt->bb[0] = dt->bb[2] = -1e30f;
                        dt->bb[1] = dt->bb[3] = 1e30f;
                        break;
                    }
                    const float sx = p[0] / p[3], sy = p[1] / p[3];
                    if (sx < dt->bb[0]) dt->bb[0] = sx;
                    if (sx > dt->bb[1]) dt->bb[1] = sx;
                    if (sy < dt->bb[2]) dt->bb[2] = sy;
                    if (sy > dt->bb[3]) dt->bb[3] = sy;
                }
                dt->eye_ok = eye_ok ? 1 : 0;
                dt->nocore = dxlu_nosplit != 0 ? DXLU_NOCORE_GLUED : 0;
                dt->ret = -1;
                dt->ret_first = 0;
                dt->pb = gfx_dxlu_proj_b() * (clip_parameters.z_is_from_0_to_1 ? 0.5f : 1.0f);
                if (ge_tri_core_ok) dxlu_core_tris++;
                dt->grp = 0;
                dt->gmode = 0;
                dt->scope = dxlu_scope_cur;
                if (ge_dbg_tri_on) ge_dbg_xlu_census(zmode);
                if (ge_dbg_tri_on) ge_dbg_dxlu_trace(key, w0, w1, w2, si, stride, dxlu_start);

                memcpy(dxlu_vbo + dxlu_vbo_len, buf_vbo + dxlu_start, nf * sizeof(float));
                dxlu_tris[dxlu_num_tris].key = key;
                /* singleton unless a group closes over it (which overwrites
                 * gkey). ZMODE_DEC strays (wall sign overlays) are glued to
                 * a z-written surface: pin them first (see DECAL PIN). */
                dxlu_tris[dxlu_num_tris].gkey =
                    (zmode == ZMODE_DEC && gfx_dxlu_pin_enabled()) ? DXLU_KEY_PINNED : key;
                dxlu_tris[dxlu_num_tris].state = si;
                dxlu_tris[dxlu_num_tris].offset = dxlu_vbo_len;
                dxlu_tris[dxlu_num_tris].nfloats = (uint16_t)nf;
                dxlu_num_tris++;
                roc_stat_tri_dxlu++;
                dxlu_vbo_len += nf;
            }

            /* triangle is deferred - remove it from the immediate batch */
            buf_vbo_len = dxlu_start;
            return;
        }
    }

    gfx_buf_tri_done();
}

static inline void gfx_sp_tri4(Gfx *cmd) {
    // the game issues gSPTri2 for quads, which uses G_TRI4 with 2 empty triangles
    uint8_t x = C1(0, 4);
    uint8_t y = C1(4, 4);
    uint8_t z = C0(0, 4);

    if(x || y || z) {
        gfx_sp_tri1(x, y, z, false);
    }

    x = C1(8, 4);
    y = C1(12, 4);
    z = C0(4, 4);

    if (x || y || z) {
        gfx_sp_tri1(x, y, z, false);
    }

    x = C1(16, 4);
    y = C1(20, 4);
    z = C0(8, 4);

    if (x || y || z) {
        gfx_sp_tri1(x, y, z, false);
    }

    x = C1(24, 4);
    y = C1(28, 4);
    z = C0(12, 4);

    if (x || y || z) {
        gfx_sp_tri1(x, y, z, false);
    }
}

static void gfx_sp_geometry_mode(uint32_t clear, uint32_t set) {
    const uint32_t gm = (rsp.geometry_mode & ~clear) | set;
    if (gm != rsp.geometry_mode) {
#if defined(GE_VISION_3D)
        const bool zchg = ((gm ^ rsp.geometry_mode) & G_ZBUFFER) != 0;
#endif
        rsp.geometry_mode = gm;
        ge_state_serial++; /* value-sensitive, see ge_state_serial */
#if defined(GE_VISION_3D)
        /* Round 52: a WORLD draw switching the z-buffer on/off moves between
         * the world law and the backdrop's infinity (ge_stereo_backdrop_sync) */
        if (zchg && ge_st.live && ge_st.world_k != 0.0f) {
            ge_stereo_backdrop_sync();
            float u[4];
            ge_stereo_near_uniform(u);
            gfx_opengl_set_stereo_near(u);
        }
#endif
    }
}

/* gfx_ge_mirror_pillars (set by G_MIRRORPILLAR_EXT around an overlay wanting
 * mirrored side bands) is defined up beside gfx_filter_2d: the sampler latch
 * reads it too (the blood overlay's filtering). */

/* transient override for pinned texrect draws (gfx_ge_draw_rect_pinned) */
static uint32_t s_GeAspectForceCenter = 0;

/* GE per-viewport pin: the CENTER pin compresses 2D about the current 3D
 * viewport's centre rather than the window's. s_GeViewportCenterNdc is that
 * centre in full-screen NDC (0 for full-width viewports, about +/-0.5 for the
 * 3P/4P quadrants); s_GeRawScissor is the last scissor in native units before
 * banding, so the mirror-pillar overlay can widen to the player's own viewport
 * and not leak into a neighbour's. */
static float s_GeViewportCenterNdc = 0.f;
/* The viewport's half-width in full-screen NDC (1 = full-width); with the
 * centre it gives the viewport's left/right edges, so HUD Centering edge
 * anchors sit flush to the current viewport (each quadrant in 3P/4P). */
static float s_GeViewportHalfWndc = 1.f;
static XYWidthHeight s_GeRawScissor = { 0, 240, 320, 240 };

/* GE HUD Centering = 16:9 (watch menu, options.c hudAnchorsToEdges): the
 * game brackets an edge HUD element in G_EXTRAGEOMETRYMODE_EXT with a
 * ONE-SIDED anchor (LEFT or RIGHT, never both) - the only EXT geometry
 * state GE ever emits. In a wide gameplay frame (pin 1) that anchor wins
 * over the forced CENTER pin, so the element's 4:3 band slides to the
 * window edge; pinned frames (pin 2) and MP frames never see it. */
/* The HUD slide (options.h PORT_HUD_ANCHOR): how far an edge anchor moves
 * the element from the centred band toward its edge, 0..1; 1 for an anchor
 * that carries no fraction (the pause pillars). */
static float s_GeHudAnchorFrac = 1.f;
#ifdef GE_IOS
/* R31-3 (R9C-3/R9B-5): the anchor carried a slide fraction (options.h
 * PORT_HUD_ANCHOR: the game's HUD - ammo, radar, messages), as opposed to
 * PORT_HUD_ANCHOR_FULL (the pause pillars, and the FPS strip, which insets
 * itself through portVideoSafeInsetHud). Only the former is kept inside the
 * shell's safe area. */
static bool s_GeHudAnchorSlide = false;
extern "C" void videoGetSafeInsetFrac(float *l, float *t, float *r, float *b);
#endif

static inline uint32_t gfx_ge_hud_anchor(void) {
    const uint32_t side = rsp.extra_geometry_mode & G_ASPECT_CENTER_EXT;
    return (gfx_ge_aspect_pin == 1 && (side == G_ASPECT_LEFT_EXT || side == G_ASPECT_RIGHT_EXT)) ? side : 0;
}
