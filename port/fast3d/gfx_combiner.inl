/* gfx_combiner.inl - shader prewarm and colour-combiner generation / lookup.
 * Part of gfx_pc.cpp's translation unit. */

/* Shader prewarm (GE_SHADERPREWARM=0 turns it off). A colour combiner's GL
 * program is compiled the first time a draw needs it, and that frame stalls
 * (one compile measured 42-66 ms on an RTX 5070 Ti). Every program compiled
 * is appended to Data/shaders.txt as "<id0> <id1>" in hex; from the next run
 * on, gfx_shader_prewarm_step compiles the listed ones a few ms per frame
 * from boot, so the front end pays for them instead of gameplay. A filter
 * change clears the pool and restarts the walk. */
extern "C" const char* portRootPath(const char* name); /* main.c */
extern "C" unsigned long long portProfNow(void);        /* pcsched.c */
static std::vector<std::pair<uint64_t, uint32_t>> ge_prewarm_ids;
static std::set<std::pair<uint64_t, uint32_t>> ge_prewarm_known;
static size_t ge_prewarm_next;
static int ge_prewarm_on = -1;
#if defined(PLATFORM_64BIT)
static std::vector<std::pair<uint64_t, uint32_t>> ge_prewarm_hd; /* round 29: HD twins (id1 | GFX_HDG_LIST_BIT) */
static size_t ge_prewarm_hd_next;
static bool hdg_on(void);
#endif

static void gfx_shader_prewarm_load(void) {
    const char* e = getenv("GE_SHADERPREWARM");
    ge_prewarm_on = (e == NULL || atoi(e) != 0);
    if (!ge_prewarm_on) {
        return;
    }
    /* shaders_base.txt ships with the release (every stage, MP and the
     * attract demos, recorded by scripts/port/record_shaders.sh) and is never
     * written; shaders.txt is this install's own list */
    static const char* const files[] = { "Data/shaders_base.txt", "Data/shaders.txt" };
    unsigned counts[2] = { 0, 0 };
    for (int k = 0; k < 2; k++) {
        FILE* f = fopen(portRootPath(files[k]), "r");
        if (f == NULL) {
            continue;
        }
        unsigned long long id0;
        unsigned id1;
        while (fscanf(f, "%llx %x", &id0, &id1) == 2) {
#if defined(PLATFORM_64BIT)
            if ((id1 & SHADER_OPT_GE_XLU_CUT) && !(id1 & SHADER_OPT_ALPHA)) {
                /* An HD twin recorded by 1.0.3 or older, whose list bit was 31.
                 * Bit 31 is upstream 1.1.0's alpha window now, always with
                 * SHADER_OPT_ALPHA: without it the shader reads the alpha of a
                 * vec3, and a combiner that does not compile is fatal - at
                 * every launch, since this file is kept across an update. */
                id1 = (id1 & ~SHADER_OPT_GE_XLU_CUT) | GFX_HDG_LIST_BIT;
            }
#endif
            const std::pair<uint64_t, uint32_t> id((uint64_t)id0, (uint32_t)id1);
            if (ge_prewarm_known.insert(id).second) {
#if defined(PLATFORM_64BIT)
                if (id1 & GFX_HDG_LIST_BIT) { /* round 29: an HD twin, built after the programs */
                    ge_prewarm_hd.push_back(id);
                    counts[k]++;
                    continue;
                }
#endif
                ge_prewarm_ids.push_back(id);
                counts[k]++;
            }
        }
        fclose(f);
    }
    if (!ge_prewarm_ids.empty()) {
        printf("ge: shaders: %u from shaders_base.txt + %u from shaders.txt, compiling them ahead of use\n",
               counts[0], counts[1]);
    }
}

static void gfx_shader_prewarm_record(uint64_t shader_id0, uint32_t shader_id1) {
    if (ge_prewarm_on != 1 || !ge_prewarm_known.insert(std::make_pair(shader_id0, shader_id1)).second) {
        return;
    }
    FILE* f = fopen(portRootPath("Data/shaders.txt"), "a");
    if (f != NULL) {
        fprintf(f, "%016llx %08x\n", (unsigned long long)shader_id0, (unsigned)shader_id1);
        fclose(f);
    }
}

/* Round 28 (doc 38 item 6): programs compiled by a DRAW rather than by the
 * prewarm walk - listed but not reached yet, or in no list (a new combiner) -
 * are what a list cannot hide. Counted, and the first 32 logged. */
static bool ge_prewarm_in_step = false;
extern "C" {
uint32_t gfx_shader_draw_compiles = 0;
uint64_t gfx_shader_draw_us = 0;
}

static struct ShaderProgram* gfx_lookup_or_create_shader_program(uint64_t shader_id0, uint32_t shader_id1) {
    struct ShaderProgram* prg = gfx_rapi->lookup_shader(shader_id0, shader_id1);
    if (prg == NULL) {
        const bool listed = ge_prewarm_known.count(std::make_pair(shader_id0, shader_id1)) != 0;
        const unsigned long long t0 = portProfNow();
        gfx_rapi->unload_shader(rendering_state.shader_program);
        prg = gfx_rapi->create_and_load_new_shader(shader_id0, shader_id1);
        rendering_state.shader_program = prg;
        ge_state_serial++;
        gfx_shader_prewarm_record(shader_id0, shader_id1);
        if (!ge_prewarm_in_step) {
            const unsigned long long us = portProfNow() - t0;
            gfx_shader_draw_compiles++;
            gfx_shader_draw_us += us;
            if (gfx_shader_draw_compiles <= 32) {
                printf("ge: shaders: draw-time compile #%u %016llx %08x (%s) %.2f ms, frame %u\n",
                       (unsigned)gfx_shader_draw_compiles, (unsigned long long)shader_id0, (unsigned)shader_id1,
                       listed ? "listed, prewarm not there yet" : "in no list", (double)us / 1000.0, (unsigned)num_dls);
            }
        }
    }
    return prg;
}

/* render thread, top of gfx_run: compile listed programs for up to 3 ms */
static void gfx_shader_prewarm_step(void) {
    if (ge_prewarm_on < 0) {
        gfx_shader_prewarm_load();
    }
#if defined(PLATFORM_64BIT)
    /* round 29: then the listed HD twins, one a frame (an ANGLE twin can take
     * hundreds of ms the first time), only while the GPU route is on */
    if (ge_prewarm_on == 1 && ge_prewarm_next >= ge_prewarm_ids.size() && ge_prewarm_hd_next < ge_prewarm_hd.size()
        && hdg_on()) {
        const std::pair<uint64_t, uint32_t>& id = ge_prewarm_hd[ge_prewarm_hd_next++];
        ge_prewarm_in_step = true;
        struct ShaderProgram* prg = gfx_lookup_or_create_shader_program(id.first, id.second & ~GFX_HDG_LIST_BIT);
        ge_prewarm_in_step = false;
        gfx_opengl_hdg_prewarm(prg);
        if (ge_prewarm_hd_next >= ge_prewarm_hd.size()) {
            printf("ge: shaders: HD twin prewarm done (%u twins)\n", (unsigned)ge_prewarm_hd.size());
        }
        return;
    }
#endif
    if (ge_prewarm_on != 1 || ge_prewarm_next >= ge_prewarm_ids.size()) {
        return;
    }
    const unsigned long long t0 = portProfNow();
    ge_prewarm_in_step = true;
    while (ge_prewarm_next < ge_prewarm_ids.size() && portProfNow() - t0 < 3000) {
        const std::pair<uint64_t, uint32_t>& id = ge_prewarm_ids[ge_prewarm_next++];
        gfx_lookup_or_create_shader_program(id.first, id.second);
    }
    ge_prewarm_in_step = false;
    if (ge_prewarm_next >= ge_prewarm_ids.size()) {
        printf("ge: shaders: prewarm done (%u programs)\n", (unsigned)ge_prewarm_ids.size());
    }
}

static void gfx_generate_cc(struct ColorCombiner* comb, const ColorCombinerKey& key) {
    bool is_2cyc = (key.options & (uint64_t)SHADER_OPT_2CYC) != 0;

    uint8_t c[2][2][4] = { { { 0 } } };
    uint64_t shader_id0 = 0;
    uint32_t shader_id1 = key.options;
    uint8_t shader_input_mapping[2][7] = { { 0 } };
    bool used_textures[2] = { false, false };
    for (int i = 0; i < 2 && (i == 0 || is_2cyc); i++) {
        uint32_t rgb_a = (key.combine_mode >> (i * 28)) & 0xf;
        uint32_t rgb_b = (key.combine_mode >> (i * 28 + 4)) & 0xf;
        uint32_t rgb_c = (key.combine_mode >> (i * 28 + 8)) & 0x1f;
        uint32_t rgb_d = (key.combine_mode >> (i * 28 + 13)) & 7;
        uint32_t alpha_a = (key.combine_mode >> (i * 28 + 16)) & 7;
        uint32_t alpha_b = (key.combine_mode >> (i * 28 + 16 + 3)) & 7;
        uint32_t alpha_c = (key.combine_mode >> (i * 28 + 16 + 6)) & 7;
        uint32_t alpha_d = (key.combine_mode >> (i * 28 + 16 + 9)) & 7;

        if (rgb_a >= 8) {
            rgb_a = G_CCMUX_0;
        }
        if (rgb_b >= 8) {
            rgb_b = G_CCMUX_0;
        }
        if (rgb_c >= 16) {
            rgb_c = G_CCMUX_0;
        }
        if (rgb_d == 7) {
            rgb_d = G_CCMUX_0;
        }

        if (rgb_a == rgb_b || rgb_c == G_CCMUX_0) {
            // Normalize
            rgb_a = G_CCMUX_0;
            rgb_b = G_CCMUX_0;
            rgb_c = G_CCMUX_0;
        }
        if (alpha_a == alpha_b || alpha_c == G_ACMUX_0) {
            // Normalize
            alpha_a = G_ACMUX_0;
            alpha_b = G_ACMUX_0;
            alpha_c = G_ACMUX_0;
        }
        if (i == 1) {
            if (rgb_a != G_CCMUX_COMBINED && rgb_b != G_CCMUX_COMBINED && rgb_c != G_CCMUX_COMBINED &&
                rgb_d != G_CCMUX_COMBINED) {
                // First cycle RGB not used, so clear it away
                c[0][0][0] = c[0][0][1] = c[0][0][2] = c[0][0][3] = G_CCMUX_0;
            }
            if (rgb_c != G_CCMUX_COMBINED_ALPHA && alpha_a != G_ACMUX_COMBINED && alpha_b != G_ACMUX_COMBINED &&
                alpha_d != G_ACMUX_COMBINED) {
                // First cycle ALPHA not used, so clear it away
                c[0][1][0] = c[0][1][1] = c[0][1][2] = c[0][1][3] = G_ACMUX_0;
            }
        }

        c[i][0][0] = rgb_a;
        c[i][0][1] = rgb_b;
        c[i][0][2] = rgb_c;
        c[i][0][3] = rgb_d;
        c[i][1][0] = alpha_a;
        c[i][1][1] = alpha_b;
        c[i][1][2] = alpha_c;
        c[i][1][3] = alpha_d;
    }
    if (!is_2cyc) {
        for (int i = 0; i < 2; i++) {
            for (int k = 0; k < 4; k++) {
                c[1][i][k] = i == 0 ? G_CCMUX_0 : G_ACMUX_0;
            }
        }
    }
    {
        uint8_t input_number[32] = { 0 };
        int next_input_number = SHADER_INPUT_1;
        for (int i = 0; i < 2 && (i == 0 || is_2cyc); i++) {
            for (int j = 0; j < 4; j++) {
                uint32_t val = 0;
                switch (c[i][0][j]) {
                    case G_CCMUX_0:
                        val = SHADER_0;
                        break;
                    case G_CCMUX_1:
                        val = SHADER_1;
                        break;
                    case G_CCMUX_TEXEL0:
                        val = SHADER_TEXEL0;
                        used_textures[0] = true;
                        break;
                    case G_CCMUX_TEXEL1:
                        val = SHADER_TEXEL1;
                        used_textures[1] = true;
                        break;
                    case G_CCMUX_TEXEL0_ALPHA:
                        val = SHADER_TEXEL0A;
                        used_textures[0] = true;
                        break;
                    case G_CCMUX_TEXEL1_ALPHA:
                        val = SHADER_TEXEL1A;
                        used_textures[1] = true;
                        break;
                    case G_CCMUX_NOISE:
                        val = SHADER_NOISE;
                        break;
                    case G_CCMUX_PRIMITIVE:
                    case G_CCMUX_PRIMITIVE_ALPHA:
                    case G_CCMUX_PRIM_LOD_FRAC:
                    case G_CCMUX_SHADE:
                    case G_CCMUX_SHADE_ALPHA:
                    case G_CCMUX_ENVIRONMENT:
                    case G_CCMUX_ENV_ALPHA:
                    case G_CCMUX_LOD_FRACTION:
                        if (input_number[c[i][0][j]] == 0) {
                            shader_input_mapping[0][next_input_number - 1] = c[i][0][j];
                            input_number[c[i][0][j]] = next_input_number++;
                        }
                        val = input_number[c[i][0][j]];
                        break;
                    case G_CCMUX_COMBINED:
                        val = SHADER_COMBINED;
                        break;
                    default:
                        sysLogPrintf(LOG_WARNING, "Unsupported ccmux: %d", c[i][0][j]);
                        break;
                }
                shader_id0 |= (uint64_t)val << (i * 32 + j * 4);
            }
        }
    }
    {
        uint8_t input_number[16] = { 0 };
        int next_input_number = SHADER_INPUT_1;
        for (int i = 0; i < 2; i++) {
            for (int j = 0; j < 4; j++) {
                uint32_t val = 0;
                switch (c[i][1][j]) {
                    case G_ACMUX_0:
                        val = SHADER_0;
                        break;
                    case G_ACMUX_TEXEL0:
                        val = SHADER_TEXEL0;
                        used_textures[0] = true;
                        break;
                    case G_ACMUX_TEXEL1:
                        val = SHADER_TEXEL1;
                        used_textures[1] = true;
                        break;
                    case G_ACMUX_LOD_FRACTION:
                        // case G_ACMUX_COMBINED: same numerical value
                        if (j != 2) {
                            val = SHADER_COMBINED;
                            break;
                        }
                        c[i][1][j] = G_CCMUX_LOD_FRACTION;
                        [[fallthrough]]; // for G_ACMUX_LOD_FRACTION
                    case G_ACMUX_1:
                        // case G_ACMUX_PRIM_LOD_FRAC: same numerical value
                        if (j != 2) {
                            val = SHADER_1;
                            break;
                        }
                        [[fallthrough]]; // for G_ACMUX_PRIM_LOD_FRAC
                    case G_ACMUX_PRIMITIVE:
                    case G_ACMUX_SHADE:
                    case G_ACMUX_ENVIRONMENT:
                        if (input_number[c[i][1][j]] == 0) {
                            shader_input_mapping[1][next_input_number - 1] = c[i][1][j];
                            input_number[c[i][1][j]] = next_input_number++;
                        }
                        val = input_number[c[i][1][j]];
                        break;
                }
                shader_id0 |= (uint64_t)val << (i * 32 + 16 + j * 4);
            }
        }
    }
    comb->shader_id0 = shader_id0;
    comb->shader_id1 = shader_id1;
    comb->used_textures[0] = used_textures[0];
    comb->used_textures[1] = used_textures[1];
    // comb->prg = gfx_lookup_or_create_shader_program(shader_id0, shader_id1);
    memcpy(comb->shader_input_mapping, shader_input_mapping, sizeof(shader_input_mapping));
}

static struct ColorCombiner* gfx_lookup_or_create_color_combiner(const ColorCombinerKey& key) {
    if (prev_combiner != color_combiner_pool.end() && prev_combiner->first == key) {
        return &prev_combiner->second;
    }

    prev_combiner = color_combiner_pool.find(key);
    if (prev_combiner != color_combiner_pool.end()) {
        return &prev_combiner->second;
    }
    gfx_flush();
    prev_combiner = color_combiner_pool.insert(std::make_pair(key, ColorCombiner())).first;
    gfx_generate_cc(&prev_combiner->second, key);
    return &prev_combiner->second;
}
