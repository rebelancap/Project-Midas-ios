/* gfx_tri_consts.inl - ours; round 19 (docs/port-ios/28), redone on upstream 1.1.0's
 * body: a fragment of gfx_sp_tri1_v, UPSTREAM'S TEXT
 * unchanged, in a file of its own so that the Bean hdmesh replay (gfx_hdm_fast_run)
 * and the GPU route (gfx_hdmesh) run the SAME source: the per-draw constants of the
 * emission that are not part of the hoisted state (fog, grayscale, the combiner
 * inputs' emission plan). Declares the locals gfx_tri_emit.inl reads: fog_rgb,
 * pixfog_mul / _ofs, gray, nk, cin_n, cin_slot (slot order: input j, then rgb /
 * alpha k: cin_slot[j * nk + k]).
 * Included three times, always inside a function whose locals carry the names and
 * types this text uses (use_alpha, use_fog, use_grayscale, comb, num_inputs). The
 * texture coordinate constants tc_* are hoisted (GeTriHoist). No include guard. */
    float fog_rgb[3] = { 0.0f, 0.0f, 0.0f };
    if (use_fog) {
        fog_rgb[0] = ge_b2f[rdp.fog_color.r];
        fog_rgb[1] = ge_b2f[rdp.fog_color.g];
        fog_rgb[2] = ge_b2f[rdp.fog_color.b];
    }
    const float pixfog_mul = (float)rsp.fog_mul;
    const float pixfog_ofs = (float)rsp.fog_offset;
    float gray[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    if (use_grayscale) {
        gray[0] = ge_b2f[rdp.grayscale_color.r];
        gray[1] = ge_b2f[rdp.grayscale_color.g];
        gray[2] = ge_b2f[rdp.grayscale_color.b];
        gray[3] = ge_b2f[rdp.grayscale_color.a]; // lerp interpolation factor (not alpha)
    }
    /* combiner inputs: kind 0 = constant (c), 1 = shade, 2 = shade alpha
     * (rgb = a, a = 0), 3 = LOD fraction from w. Resolved into an emission
     * plan, one slot per (input, rgb | alpha) in emission order with the
     * constants already as floats, and kept across triangles while the
     * combiner, the input count, the alpha use, G_TL_LOD and the prim / env
     * colours are the same (the colour setters do not move ge_state_serial). */
    const int nk = 1 + (use_alpha ? 1 : 0);
    {
        const uint64_t colors = (uint64_t)rdp.prim_color.r | ((uint64_t)rdp.prim_color.g << 8)
            | ((uint64_t)rdp.prim_color.b << 16) | ((uint64_t)rdp.prim_color.a << 24)
            | ((uint64_t)rdp.env_color.r << 32) | ((uint64_t)rdp.env_color.g << 40)
            | ((uint64_t)rdp.env_color.b << 48) | ((uint64_t)rdp.env_color.a << 56);
        const uint32_t misc = (uint32_t)num_inputs | ((uint32_t)nk << 8)
            | ((rdp.other_mode_h & G_TL_LOD) ? (1u << 16) : 0u) | ((uint32_t)rdp.prim_lod_fraction << 24);
        if (ge_cin_plan.comb != comb || ge_cin_plan.pool_gen != ge_comb_pool_gen
            || ge_cin_plan.colors != colors || ge_cin_plan.misc != misc) {
            ge_cin_plan.comb = comb;
            ge_cin_plan.pool_gen = ge_comb_pool_gen;
            ge_cin_plan.colors = colors;
            ge_cin_plan.misc = misc;
            uint32_t n = 0;
            for (int j = 0; j < num_inputs && j < 7; j++) {
                for (int k = 0; k < nk; k++) {
                    uint8_t kind = 0;
                    struct RGBA c = { 0, 0, 0, 0 };
                    switch (comb->shader_input_mapping[k][j]) {
                            // Note: CCMUX constants and ACMUX constants used here have same value, which is why this works
                            // (except LOD fraction).
                        case G_CCMUX_PRIMITIVE:
                            c = rdp.prim_color;
                            break;
                        case G_CCMUX_SHADE:
                            kind = 1;
                            break;
                        case G_CCMUX_SHADE_ALPHA:
                            kind = 2;
                            break;
                        case G_CCMUX_ENVIRONMENT:
                            c = rdp.env_color;
                            break;
                        case G_CCMUX_PRIMITIVE_ALPHA:
                            c.r = c.g = c.b = rdp.prim_color.a;
                            break;
                        case G_CCMUX_ENV_ALPHA:
                            c.r = c.g = c.b = rdp.env_color.a;
                            break;
                        case G_CCMUX_PRIM_LOD_FRAC:
                            c.r = c.g = c.b = rdp.prim_lod_fraction;
                            break;
                        case G_CCMUX_LOD_FRACTION:
                            if (rdp.other_mode_h & G_TL_LOD) {
                                kind = 3;
                            } else {
                                c.r = c.g = c.b = c.a = 255;
                            }
                            break;
                        case G_ACMUX_PRIM_LOD_FRAC:
                            c.a = rdp.prim_lod_fraction;
                            break;
                        default:
                            break;
                    }
                    struct GeCinSlot* sl = &ge_cin_plan.slot[n++];
                    sl->kind = kind;
                    sl->k = (uint8_t)k;
                    if (k == 0) {
                        sl->c[0] = ge_b2f[c.r];
                        sl->c[1] = ge_b2f[c.g];
                        sl->c[2] = ge_b2f[c.b];
                    } else {
                        sl->c[0] = ge_b2f[c.a];
                        sl->c[1] = sl->c[2] = 0.0f;
                    }
                }
            }
            ge_cin_plan.n = n;
        }
    }
    const uint32_t cin_n = ge_cin_plan.n;
    const struct GeCinSlot* const cin_slot = ge_cin_plan.slot;

