/* gfx_texpack.inl - ours (the Apple port): texture packs and the XBLA release's
 * pictures at import, resident pictures, the async decode swap-in, the xBR 2D
 * upscale. Included once by gfx_texture.inl, ahead of import_texture; its hooks
 * in upstream's text are few. */
#if defined(PLATFORM_64BIT)
/* ---- Round 11 (XBLA step 2, docs/port-ios/20-round11-texpack.md) ---------
 * Texture packs and the numbered GoldenEye XBLA pictures, from
 * GoldenEye-Decomp-ios engine/port/fast3d/gfx_pc.cpp (55a3a9c8; its round
 * 19c, D-095), spliced into Midas's own import_texture(). The helpers are the
 * donor's gfx_pad_replacement() / gfx_replacement_alpha() (themselves after
 * Perfect Dark's, dabs-mod fast3d/gfx_pc.cpp, MIT). Midas has no
 * import_decode_only mode, so the alpha borrow decodes the N64 texels through
 * Midas's own importers with the backend's upload swapped for a capture
 * (ge_texpack_decode_n64). Render thread only, like the rest of the cache. */
static bool ge_texpack_on = false;         /* texpackActive(), sampled once a frame (gfx_start_frame) */
static uint32_t gfx_texpack_hits = 0;
static uint32_t gfx_texpack_xbla_hits = 0;
static uint32_t gfx_texpack_glyph_hits = 0;   /* round 43: of those, the release's font glyphs */
static uint64_t gfx_texpack_us = 0;
extern "C" void gfx_texpack_stats(uint32_t* hits, uint32_t* xbla_hits, uint64_t* us) {
    if (hits) *hits = gfx_texpack_hits;
    if (xbla_hits) *xbla_hits = gfx_texpack_xbla_hits;
    if (us) *us = gfx_texpack_us;
}

/* A pack replaces the pixels and nothing else: every UV is normalised by the
 * N64 tile (u / tex_width), not by what was uploaded, so a bigger image needs
 * no other allowance -- except where the N64 row is padded past the tile (a
 * 33-wide CI4 tile is 48 texels of data), where an emulator pack's image of
 * the tile alone is put on a canvas of the padded shape. (donor, verbatim) */
static uint8_t* gfx_pad_replacement(uint8_t* rep, int32_t* rep_width, int32_t* rep_height,
        uint32_t tile_w, uint32_t tile_h, uint32_t pad_w, uint32_t pad_h) {
    const uint32_t w = (uint32_t)*rep_width;
    const uint32_t h = (uint32_t)*rep_height;
    if ((tile_w == pad_w && tile_h == pad_h) || tile_w == 0 || tile_h == 0
            || tile_w > pad_w || tile_h > pad_h || w == 0 || h == 0) {
        return rep;
    }
    if ((uint64_t)w * pad_h == (uint64_t)h * pad_w) {
        return rep;
    }
    const uint32_t out_w = (uint32_t)lround((double)w * pad_w / tile_w);
    const uint32_t out_h = (uint32_t)lround((double)h * pad_h / tile_h);
    if (out_w < w || out_h < h || out_w > 16384 || out_h > 16384) {
        return rep;
    }
    uint8_t* out = (uint8_t*)malloc((size_t)out_w * out_h * 4);
    if (!out) {
        return rep;
    }
    for (uint32_t y = 0; y < out_h; y++) {
        const uint8_t* src = rep + (size_t)(y < h ? y : h - 1) * w * 4;
        uint8_t* dst = out + (size_t)y * out_w * 4;
        memcpy(dst, src, (size_t)w * 4);
        for (uint32_t x = w; x < out_w; x++) {
            memcpy(dst + (size_t)x * 4, src + (size_t)(w - 1) * 4, 4);
        }
    }
    texpackFreeReplacement(rep);
    *rep_width = (int32_t)out_w;
    *rep_height = (int32_t)out_h;
    return out;
}

/* The decode-only capture: the importers below end in
 * gfx_rapi->upload_texture(buf, w, h); while ge_texpack_decode_n64 runs, that
 * call lands here instead and records the image (tex_upload_buffer or a
 * mask-wrap buffer, both live until the next import). */
static const uint8_t* ge_tp_cap_buf;
static uint32_t ge_tp_cap_w, ge_tp_cap_h;
static void ge_tp_capture_upload(const uint8_t* rgba32_buf, uint32_t width, uint32_t height) {
    ge_tp_cap_buf = rgba32_buf;
    ge_tp_cap_w = width;
    ge_tp_cap_h = height;
}

/* The N64 texels as Midas's own import would draw them, without uploading:
 * the same format dispatch as import_texture's tail (minus the RGBA16-with-
 * TLUT water arm, which has no alpha to borrow, and minus its fatal arms).
 * 1 and the image in ge_tp_cap_*, or 0. */
static int ge_texpack_decode_n64(int tile, const LoadedTexture& loaded_texture, uint8_t fmt, uint8_t siz) {
    struct GfxRenderingAPI cap = *gfx_rapi;
    struct GfxRenderingAPI* real = gfx_rapi;
    cap.upload_texture = ge_tp_capture_upload;
    ge_tp_cap_buf = nullptr;
    ge_tp_cap_w = ge_tp_cap_h = 0;
    gfx_rapi = &cap;
    const bool ci_as_i = fmt == G_IM_FMT_CI && rdp.palette_fmt == G_TT_NONE;
    const GeTexelDecoder decode = (fmt < 5 && siz < 4) ? ge_texel_decoders[ci_as_i ? G_IM_FMT_I : fmt][siz] : NULL;
    if (fmt == G_IM_FMT_RGBA && siz == G_IM_SIZ_16b) {
        import_texture_rgba16(tile, loaded_texture);
    } else if (fmt == G_IM_FMT_CI && siz == G_IM_SIZ_8b && !ci_as_i) {
        import_texture_ci8(tile, loaded_texture);
    } else if (decode != NULL) {
        import_texture_decode(tile, loaded_texture, decode, siz, true);
    }
    gfx_rapi = real;
    return ge_tp_cap_buf != nullptr && ge_tp_cap_w != 0 && ge_tp_cap_h != 0;
}

static void gfx_replacement_alpha_core(uint8_t* rep, int32_t rep_width, int32_t rep_height,
        const uint8_t* orig, uint32_t ow, uint32_t oh, bool intensity);

/* An opaque replacement for a texture the game draws with alpha takes the
 * original's alpha (an I texture: its own luminance). The XBLA release's N64
 * copies went to DXT1 without theirs; an emulator pack missing an _a file has
 * the same hole. (donor, with Midas's decode-only capture) */
static void gfx_replacement_alpha(uint8_t* rep, int32_t rep_width, int32_t rep_height,
        int tile, const LoadedTexture& loaded_texture, uint8_t fmt, uint8_t siz) {
    const size_t count = (size_t)rep_width * rep_height;
    if (!rep || rep_width <= 0 || rep_height <= 0) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        if (rep[i * 4 + 3] != 255) {
            return;
        }
    }
    if (fmt == G_IM_FMT_RGBA && siz == G_IM_SIZ_16b && rdp.palette_fmt != 0) {
        return; /* GE water (RGBA16 through the TLUT): opaque, nothing to borrow */
    }
    if (!ge_texpack_decode_n64(tile, loaded_texture, fmt, siz)) {
        return;
    }
    const bool intensity = fmt == G_IM_FMT_I || (fmt == G_IM_FMT_CI && rdp.palette_fmt == G_TT_NONE);
    gfx_replacement_alpha_core(rep, rep_width, rep_height, ge_tp_cap_buf, ge_tp_cap_w, ge_tp_cap_h, intensity);
}

/* The borrow itself, from the N64 image `orig` (ow x oh RGBA) as Midas's
 * import draws it. Round 40: split out so a picture decoded on the worker
 * borrows from the N64 image the miss uploaded (gfx_texpack_pump). */
static void gfx_replacement_alpha_core(uint8_t* rep, int32_t rep_width, int32_t rep_height,
        const uint8_t* orig, uint32_t ow, uint32_t oh, bool intensity) {
    const size_t count = (size_t)rep_width * rep_height;
    bool translucent = false;
    for (size_t i = 0; i < (size_t)ow * oh; i++) {
        if (orig[i * 4 + 3] != 255) {
            translucent = true;
            break;
        }
    }
    if (!translucent) {
        return;
    }
    if (intensity) {
        for (size_t i = 0; i < count; i++) {
            uint8_t* p = rep + i * 4;
            p[3] = (uint8_t)((p[0] * 77 + p[1] * 151 + p[2] * 28) >> 8);
        }
        return;
    }
    const float sx = (float)ow / (float)rep_width;
    const float sy = (float)oh / (float)rep_height;
    for (int32_t y = 0; y < rep_height; y++) {
        float v = ((float)y + 0.5f) * sy - 0.5f;
        if (v < 0.0f) v = 0.0f;
        uint32_t y0 = (uint32_t)v;
        if (y0 >= oh - 1) { y0 = oh - 1; v = (float)y0; }
        const uint32_t y1 = y0 + 1 < oh ? y0 + 1 : y0;
        const float fy = v - (float)y0;
        const uint8_t* row0 = orig + (size_t)y0 * ow * 4;
        const uint8_t* row1 = orig + (size_t)y1 * ow * 4;
        uint8_t* out = rep + (size_t)y * rep_width * 4;
        for (int32_t x = 0; x < rep_width; x++) {
            float u = ((float)x + 0.5f) * sx - 0.5f;
            if (u < 0.0f) u = 0.0f;
            uint32_t x0 = (uint32_t)u;
            if (x0 >= ow - 1) { x0 = ow - 1; u = (float)x0; }
            const uint32_t x1 = x0 + 1 < ow ? x0 + 1 : x0;
            const float fx = u - (float)x0;
            const float a0 = row0[x0 * 4 + 3] * (1.0f - fx) + row0[x1 * 4 + 3] * fx;
            const float a1 = row1[x0 * 4 + 3] * (1.0f - fx) + row1[x1 * 4 + 3] * fx;
            out[x * 4 + 3] = (uint8_t)(a0 * (1.0f - fy) + a1 * fy + 0.5f);
        }
    }
}

/* Round 18 (D-316, ported): resident pictures. A Tier C (Bean) picture is
 * pinned in host memory for its whole level (texpack.c); before this, every
 * texture-cache miss on its stand-in copied it (texpackLoadReplacement's
 * beanLookup memcpy) and uploaded it again, and its FIRST sight - a room
 * coming into view, a camera cut, the gun - paid that upload inside a frame.
 * Now each picture is uploaded ONCE into a GL texture of its own by
 * gfx_resident_pump() at the top of a frame, before its display list: the
 * level's whole set at its first frame, anything registered later at the top
 * of the next. A cache entry for the stand-in then BINDS that texture
 * (TextureCacheValue::resident) instead of uploading; an eviction costs
 * nothing to undo. Sampler state lives with the texture
 * (gfx_resident_sampler), since several cache keys may name one stand-in. A
 * new level (texpackForgetBeanPictures bumps the generation) drops every
 * resident texture after clearing the cache that refers to them.
 * Video.TexturePrewarm=0 restores the copy-and-upload path.
 * Midas differences: the GL backend builds mip chains lazily per texture id
 * (gl_has_mips), so the pump builds each resident's chain right after its
 * upload through the backend's own G_TL_LOD sampler path; the sampler state
 * also carries Midas's mip flag; and a retained-list replay invalidates it
 * (ge_resident_epoch). */
static std::unordered_map<const void*, int32_t> gfx_resident_index;
static std::unordered_map<const void*, int32_t> gfx_resident_by_pixels; /* D-317 */
static uint32_t gfx_resident_gen = 0;      /* texpack's generation the table belongs to */
static int32_t gfx_resident_next = 0;      /* texpackBeanVisit cursor */
static int gfx_resident_on = -1;           /* Video.TexturePrewarm as last applied */
static uint32_t gfx_texpack_resident_binds = 0;   /* misses served by a resident picture */
extern "C" {
uint32_t gfx_resident_uploads = 0;         /* pictures uploaded by the pump, whole run */
uint64_t gfx_resident_us = 0;              /* time in those uploads, whole run */
}

static void gfx_resident_drop_all(void) {
    gfx_texture_cache_clear();   /* no entry may name a texture deleted below */
    for (const GfxResident& r : gfx_residents) {
        gfx_rapi->delete_texture(r.texture_id);
    }
    gfx_residents.clear();
    gfx_resident_index.clear();
    gfx_resident_by_pixels.clear();
}

struct GfxResidentUpload {
    uint32_t count;
    uint64_t bytes;
    uint32_t shared;     /* stand-ins mapped onto an uploaded picture's texture */
};

static void gfx_resident_upload_cb(void* ctx, const void* addr, const uint8_t* rgba, int32_t w, int32_t h) {
    GfxResidentUpload* u = (GfxResidentUpload*)ctx;
    if (!rgba || w <= 0 || h <= 0) {
        return;
    }
    if (gfx_resident_index.find(addr) != gfx_resident_index.end()) {
        return;
    }
    auto px = gfx_resident_by_pixels.find((const void*)rgba);
    if (px != gfx_resident_by_pixels.end()) {
        gfx_resident_index[addr] = px->second;   /* D-317: the same pixels, already up */
        u->shared++;
        return;
    }
    GfxResident r = {};
    r.texture_id = gfx_rapi->new_texture();
    r.w = (uint32_t)w;
    r.h = (uint32_t)h;
    gfx_rapi->select_texture(0, r.texture_id, false);
    gfx_rapi->upload_texture(rgba, (uint32_t)w, (uint32_t)h);
    /* the mip chain now, in the load frame: most stand-ins are drawn with LOD
     * on (the rooms' lists), which would otherwise build it at the first draw.
     * The sampler state this leaves is not recorded (state_valid stays false),
     * so the first real draw sets its own. */
    gfx_rapi->set_sampler_parameters(0, true, 0, 0, true);
    ge_alpha_class(rgba, (uint32_t)w, (uint32_t)h, &r.alpha_class, &r.alpha_mid);
    gfx_resident_index[addr] = (int32_t)gfx_residents.size();
    gfx_resident_by_pixels[(const void*)rgba] = (int32_t)gfx_residents.size();
    gfx_residents.push_back(r);
    u->count++;
    u->bytes += (uint64_t)w * (uint64_t)h * 4u;
}

/* Round 28 (doc 38 item 4): gfx_opengl.cpp, D-328's first-sample draws. */
extern "C" unsigned gfx_opengl_prewarm_sample(const uint32_t* ids, size_t n);
extern "C" {
uint32_t gfx_resident_sampled = 0;          /* pictures given a first-sample draw, whole run */
uint64_t gfx_resident_sample_us = 0;        /* time in those draws (CPU submit), whole run */
}

/* Top of a frame, render thread: upload what was registered since the last
 * call. Binds texture unit 0 for its uploads, so the next draw re-binds. */
static void gfx_resident_pump(void) {
    const int on = texpackPicturePrewarm();
    if (on != gfx_resident_on) {
        if (gfx_resident_on > 0) {
            gfx_resident_drop_all();
        }
        gfx_resident_on = on;
        gfx_resident_gen = 0;   /* (re)start from the registry's beginning */
        gfx_resident_next = 0;
    }
    if (!on) {
        return;
    }
    const uint64_t t0 = portProfNow();
    GfxResidentUpload u = { 0, 0, 0 };
    size_t first_new = gfx_residents.size();
    int n = texpackBeanVisit(&gfx_resident_gen, &gfx_resident_next, gfx_resident_upload_cb, &u);
    if (n < 0) {
        if (!gfx_residents.empty()) {
            gfx_resident_drop_all();
        }
        first_new = 0;
        n = texpackBeanVisit(&gfx_resident_gen, &gfx_resident_next, gfx_resident_upload_cb, &u);
    }
    if (u.count) {
        const uint64_t us = portProfNow() - t0;
        /* Round 28 (D-328): sample each new picture once, off-screen, so
         * ANGLE-Metal's deferred copy + mip build run now. Video.Texture-
         * PrewarmDraw (1 on iOS); GE_TEXPREWARM_DRAW=0/1 overrides it. */
        static int env_draw = -2;
        if (env_draw == -2) {
            const char* e = getenv("GE_TEXPREWARM_DRAW");
            env_draw = e ? (atoi(e) != 0) : -1;
        }
        const bool do_draw = env_draw >= 0 ? env_draw != 0 : texpackPrewarmDraw() != 0;
        unsigned sampled = 0;
        uint64_t sample_us = 0;
        if (do_draw && first_new < gfx_residents.size()) {
            static std::vector<uint32_t> ids;
            ids.clear();
            for (size_t k = first_new; k < gfx_residents.size(); k++) {
                ids.push_back(gfx_residents[k].texture_id);
            }
            const uint64_t s0 = portProfNow();
            sampled = gfx_opengl_prewarm_sample(ids.data(), ids.size());
            sample_us = portProfNow() - s0;
            gfx_resident_sampled += sampled;
            gfx_resident_sample_us += sample_us;
        }
        gfx_resident_uploads += u.count;
        gfx_resident_us += us;
        rdp.textures_changed[0] = rdp.textures_changed[1] = true;
        rendering_state.textures[0] = nullptr;
        ge_state_serial++;
        printf("ge: texprewarm: frame %u: %u picture%s (%.1f MB) uploaded in %.1f ms; %u resident;"
               " first-sample draws %u in %.2f ms\n",
               (unsigned)num_dls, u.count, u.count == 1 ? "" : "s", (double)u.bytes / (1024.0 * 1024.0),
               (double)us / 1000.0, (unsigned)gfx_residents.size(), sampled, (double)sample_us / 1000.0);
    }
    if (u.shared) {
        printf("ge: texprewarm: frame %u: %u stand-in%s on pictures already up (decoded ahead)\n",
               (unsigned)num_dls, u.shared, u.shared == 1 ? "" : "s");
    }
}

/* ge_texpack_import, on a cache miss whose source is a stand-in: bind its
 * resident texture instead of uploading. False when it is not one (or the
 * table belongs to another level's registry): the caller goes on as before. */
static bool gfx_resident_bind(int i, const uint8_t* addr) {
    if (gfx_residents.empty() || gfx_resident_on <= 0 || gfx_resident_gen != texpackBeanGeneration()) {
        return false;
    }
    auto f = gfx_resident_index.find((const void*)addr);
    if (f == gfx_resident_index.end() || !rendering_state.textures[i]) {
        return false;
    }
    GfxResident& r = gfx_residents[f->second];
    TextureCacheNode* node = rendering_state.textures[i];
    /* the id the miss allocated goes back unused */
    gfx_texture_cache.free_texture_ids.push_back(node->second.texture_id);
    node->second.texture_id = r.texture_id;
    node->second.resident = f->second;
    node->second.alpha_class = r.alpha_class; /* 1.1.0: solid-core XLU's question, answered at the upload */
    node->second.alpha_mid = r.alpha_mid;
    const bool valid = r.state_valid && r.epoch == ge_resident_epoch;
    if (valid) {
        node->second.linear_filter = r.linear;
        node->second.mip_filter = r.mip;
        node->second.cms = r.cms;
        node->second.cmt = r.cmt;
    }
    gfx_rapi->select_texture(i, r.texture_id, valid ? r.linear : false);
    return true;
}

/* The draw path's sampler update for a resident entry: the state is the
 * texture's, shared by every entry that binds it. */
static void gfx_resident_sampler(int i, TextureCacheValue& tv, bool linear_filter, bool mip_filter,
                                 uint32_t cms, uint32_t cmt) {
    GfxResident& r = gfx_residents[tv.resident];
    if (!r.state_valid || r.epoch != ge_resident_epoch || r.linear != linear_filter || r.mip != mip_filter
        || r.cms != cms || r.cmt != cmt) {
        gfx_flush();
        gfx_rapi->set_sampler_parameters(i, linear_filter, cms, cmt, mip_filter);
        r.state_valid = true;
        r.epoch = ge_resident_epoch;
        r.linear = linear_filter;
        r.mip = mip_filter;
        r.cms = (uint8_t)cms;
        r.cmt = (uint8_t)cmt;
    }
    tv.linear_filter = linear_filter;
    tv.mip_filter = mip_filter;
    tv.cms = (uint8_t)cms;
    tv.cmt = (uint8_t)cmt;
}

/* ---- Round 40 (docs/port-ios/53-round40-packdecode.md): pack pictures decoded
 * off the render thread. A cache miss whose pack picture is still decoding on
 * texpack's worker (ge-texpack) imports the N64 texels as usual and leaves a
 * GeTpPending here: the entry's key / serial / texture name, the ticket, what
 * gfx_pad_replacement needs, and a copy of the N64 image the miss uploaded
 * (the alpha borrow's source, gfx_replacement_alpha_core). At the top of a
 * later frame gfx_texpack_pump uploads the picture into a FRESH texture name
 * and swaps it into the entry, as round 37's upscale pump does (redefining a
 * name the last frame drew made ANGLE-Metal wait). Render thread only. */
struct GeTpPending {
    TextureCacheKey key;
    uint32_t serial = 0, texture_id = 0;
    texpackticket ticket = { nullptr, 0 };
    uint32_t tile_w = 0, tile_h = 0, pad_w = 0, pad_h = 0;
    bool intensity = false, water = false;
    uint32_t ow = 0, oh = 0;
    std::vector<uint8_t> orig;
    uint32_t polls = 0;
};
static std::vector<GeTpPending> ge_tp_queue;
static GeTpPending ge_tp_cur;
static bool ge_tp_arm = false;          /* ge_texpack_import -> GeTpCapture, same miss */
static uint32_t gfx_tp_swapped = 0;     /* pictures swapped into live entries, whole run */
static uint32_t gfx_tp_stale = 0;       /* waiting entries gone / renamed / never decoded, whole run */
static uint64_t gfx_tp_pump_us = 0;     /* time in the pumps, whole run */

/* The donor's texpackActive() block, on a cache miss (import_texture). 1 when
 * a pack / XBLA / Bean picture was uploaded for these texels (the caller
 * returns), 0 to import the N64 texels as before. */
static int ge_texpack_import(int i, int tile, LoadedTexture& loaded_texture, uint8_t fmt, uint8_t siz) {
    const uint8_t* orig_addr = loaded_texture.addr;
    const uint64_t tp0 = portProfNow();
    if (gfx_resident_bind(i, orig_addr)) {
        /* round 18 (D-316): a resident picture - no copy, no upload. Its UVs
         * are exact, as on the upload path below (GE_EXT_PROBE_NOEXACT's
         * A/B is the upload path's; Video.TexturePrewarm=0 reaches it). */
        rendering_state.textures[i]->second.exact_uv = true;
        rendering_state.textures[i]->second.replaced = true;
        ++gfx_texpack_resident_binds;
        gfx_texpack_us += portProfNow() - tp0;
        return 1;
    }
    const uint32_t tex_row_bytes =
        rdp.texture_tile[tile].line_size_bytes * (siz == G_IM_SIZ_32b ? 2 : 1);
    int32_t rep_width = 0, rep_height = 0;
    char src = 0;
    texpackticket ticket = { nullptr, 0 };
    uint8_t* rep = texpackLoadReplacementAsync(orig_addr, loaded_texture.size_bytes,
            (int32_t)rdp.texture_tile[tile].width, (int32_t)rdp.texture_tile[tile].height,
            siz, tex_row_bytes, &rep_width, &rep_height, &src, &ticket);
    if (!rep) {
        if (ticket.key != nullptr && rendering_state.textures[i] != nullptr) {
            /* round 40: a pack picture still decoding on the worker - the
             * N64 texels go up below (GeTpCapture keeps a copy for the alpha
             * borrow) and gfx_texpack_pump swaps the picture in when it lands */
            ge_tp_cur = GeTpPending();
            ge_tp_cur.ticket = ticket;
            ge_tp_cur.tile_w = rdp.texture_tile[tile].width;
            ge_tp_cur.tile_h = rdp.texture_tile[tile].height;
            ge_tp_cur.pad_w = (tex_row_bytes * 2) >> siz;
            ge_tp_cur.pad_h = tex_row_bytes ? loaded_texture.size_bytes / tex_row_bytes : 0;
            ge_tp_cur.intensity = fmt == G_IM_FMT_I || (fmt == G_IM_FMT_CI && rdp.palette_fmt == G_TT_NONE);
            ge_tp_cur.water = fmt == G_IM_FMT_RGBA && siz == G_IM_SIZ_16b && rdp.palette_fmt != 0;
            ge_tp_arm = true;
        }
        gfx_texpack_us += portProfNow() - tp0;
        return 0;
    }
    if (src == 'b') {
        /* Tier C: a Bean picture on its stand-in tile -- the whole picture IS
         * the tile (no N64 row padding to mimic, no N64 alpha to borrow), and
         * its UVs are exact. Inert until step 4 registers a picture. */
        /* round 12: GE_EXT_PROBE_NOEXACT=1 (dev, with the GE_EXT_PROBE harness,
         * port/apple/extprobe.c) keeps the N64 half-texel bias on Bean pictures,
         * the A/B for exact_uv. Read here, on a cache miss only. */
        static int no_exact = -1;
        if (no_exact < 0) {
            const char* e = getenv("GE_EXT_PROBE_NOEXACT");
            no_exact = (e != NULL && e[0] != '\0' && e[0] != '0') ? 1 : 0;
        }
        if (rendering_state.textures[i] && !no_exact) {
            rendering_state.textures[i]->second.exact_uv = true;
        }
    } else if (src == 'g') {
        /* round 43 (doc 60): the XBLA release's glyph, built for the whole
         * tile the game uploads at an integer scale (xblafont.c): no N64 row
         * padding to mimic, its own coverage for alpha */
        if (rendering_state.textures[i]) {
            rendering_state.textures[i]->second.hd_glyph = true;
        }
    } else {
        const uint32_t pad_w = (tex_row_bytes * 2) >> siz;
        const uint32_t pad_h = tex_row_bytes ? loaded_texture.size_bytes / tex_row_bytes : 0;
        static int mask_canvas = -1;   /* GE_NOMASKCANVAS=1: round 43's padding, for A/B */
        if (mask_canvas < 0) {
            mask_canvas = getenv("GE_NOMASKCANVAS") == NULL;
        }
        if (src == 'x' && mask_canvas && ge_maskwrap_tile(tile, pad_w)) {
            /* round 44 (doc 62): a mask-wrapped tile went up at its mask's
             * size (ge_upload_masked) and its UVs are sized the same way, so
             * the XBLA picture goes on a canvas of that shape, picture at the
             * top left as the N64 rows are. Without this the mission folder's
             * level icons (68x44 I8, masks 128x64) drew their lower part
             * stretched with Video.XblaSameSize on - doc 60 §3's "upside
             * down" same-size 2D pictures. */
            static uint32_t logged = 0;
            if (logged++ < 8) {
                sysLogPrintf(LOG_NOTE, "texpack: XBLA %dx%d picture for a mask-wrapped %ux%u tile: on a %ux%u canvas",
                             rep_width, rep_height, rdp.texture_tile[tile].width, rdp.texture_tile[tile].height,
                             1u << rdp.texture_tile[tile].masks, 1u << rdp.texture_tile[tile].maskt);
            }
            rep = gfx_pad_replacement(rep, &rep_width, &rep_height, rdp.texture_tile[tile].width,
                    rdp.texture_tile[tile].height, 1u << rdp.texture_tile[tile].masks,
                    1u << rdp.texture_tile[tile].maskt);
        } else {
            rep = gfx_pad_replacement(rep, &rep_width, &rep_height,
                    rdp.texture_tile[tile].width, rdp.texture_tile[tile].height, pad_w, pad_h);
        }
        gfx_replacement_alpha(rep, rep_width, rep_height, tile, loaded_texture, fmt, siz);
    }
    if (rendering_state.textures[i] && rendering_state.textures[i]->second.alpha_class == 0) {
        /* 1.1.0, solid-core XLU (ge_upload_note_alpha): a picture with an
         * alpha of its own is scanned here. One that took the N64 image's
         * (gfx_replacement_alpha decoded it, which noted its class) keeps that
         * image's answer: the borrow's bilinear ramp is wider than 3 texels
         * and would no longer read as a mask. */
        ge_upload_note_alpha(rep, (uint32_t)rep_width, (uint32_t)rep_height);
    }
    gfx_rapi->upload_texture(rep, (uint32_t)rep_width, (uint32_t)rep_height);
    texpackFreeReplacement(rep);
    if (rendering_state.textures[i]) {
        rendering_state.textures[i]->second.replaced = true;
    }
    if (src == 'x' || src == 'g') ++gfx_texpack_xbla_hits; else ++gfx_texpack_hits;
    if (src == 'g') ++gfx_texpack_glyph_hits;
    gfx_texpack_us += portProfNow() - tp0;
    return 1;
}

/* Round 40: RAII over import_texture's N64 path when ge_texpack_import left a
 * picture decoding: the N64 image goes up as always and a copy is kept; on
 * every exit the entry the lookup made is queued for gfx_texpack_pump. */
static struct GfxRenderingAPI* ge_tp_real = nullptr;
static bool ge_tp_have = false;
static void ge_tp_upload(const uint8_t* rgba32_buf, uint32_t width, uint32_t height) {
    ge_tp_real->upload_texture(rgba32_buf, width, height);
    ge_tp_cur.ow = width;
    ge_tp_cur.oh = height;
    ge_tp_cur.orig.assign(rgba32_buf, rgba32_buf + (size_t)width * height * 4);
    ge_tp_have = true;
}
struct GeTpCapture {
    struct GfxRenderingAPI cap;
    int slot = -1;
    GeTpCapture(int i, const TextureCacheKey& key) {
        if (!ge_tp_arm) {
            return;
        }
        ge_tp_arm = false;
        if (rendering_state.textures[i] == nullptr) {
            return;
        }
        ge_tp_cur.key = key;
        ge_tp_have = false;
        ge_tp_real = gfx_rapi;
        cap = *gfx_rapi;
        cap.upload_texture = ge_tp_upload;
        gfx_rapi = &cap;
        slot = i;
    }
    ~GeTpCapture() {
        if (slot < 0) {
            return;
        }
        gfx_rapi = ge_tp_real;
        TextureCacheNode* node = rendering_state.textures[slot];
        if (ge_tp_have && node != nullptr && node->first == ge_tp_cur.key && !gfx_tcv_resident(node->second)) {
            ge_tp_cur.serial = node->second.serial;
            ge_tp_cur.texture_id = node->second.texture_id;
            ge_tp_queue.push_back(std::move(ge_tp_cur));
        }
        ge_tp_cur = GeTpPending();
        ge_tp_have = false;
    }
    bool armed() const { return slot >= 0; }
};

/* gfx_roomcache.inl (below): a retained list that holds the entry names its
 * texture in its draw state; point it at the new name instead of letting the
 * list recapture. */
static void roc_retarget_texture(const TextureCacheKey& key, uint32_t serial, uint32_t old_id, uint32_t new_id);

/* Top of a frame, render thread, before the clear: texpack's frame work (the
 * index, decode-ahead requests, finished decodes into its keep cache), then
 * every waiting entry whose picture has landed gets it, oldest first, for up
 * to GE_TP_BUDGET_US of this frame (at least one); the rest wait. Entries that
 * are gone, renamed (an upscale, an eviction and re-import) or whose picture
 * will never come are dropped and keep their N64 texels until their next miss. */
#define GE_TP_BUDGET_US 4000
#define GE_TP_MAX_POLLS 3600   /* a minute at 60: give up on a picture that never lands */
static void gfx_texpack_pump(void) {
    const uint64_t t0 = portProfNow();
    texpackFrame();
    if (ge_tp_queue.empty()) {
        return;
    }
    unsigned done = 0, stale = 0;
    uint64_t bytes = 0;
    size_t keep = 0;
    bool any_gl = false;
    for (size_t k = 0; k < ge_tp_queue.size(); k++) {
        GeTpPending& p = ge_tp_queue[k];
        bool drop = false;
        TextureCacheMap::iterator it = gfx_texture_cache.map.find(p.key);
        if (it == gfx_texture_cache.map.end() || it->second.serial != p.serial
            || it->second.texture_id != p.texture_id || gfx_tcv_resident(it->second)) {
            drop = true;
        } else if (done > 0 && portProfNow() - t0 >= GE_TP_BUDGET_US) {
            /* out of time this frame: wait */
        } else {
            uint8_t* rep = nullptr;
            int32_t rw = 0, rh = 0;
            const int r = texpackTicketPoll(&p.ticket, &rep, &rw, &rh);
            if (r < 0 || (r == 0 && ++p.polls > GE_TP_MAX_POLLS)) {
                drop = true;
            } else if (r > 0) {
                rep = gfx_pad_replacement(rep, &rw, &rh, p.tile_w, p.tile_h, p.pad_w, p.pad_h);
                if (!p.water && !p.orig.empty()) {
                    bool opaque = true;
                    for (size_t q = 0, n = (size_t)rw * rh; q < n; q++) {
                        if (rep[q * 4 + 3] != 255) {
                            opaque = false;
                            break;
                        }
                    }
                    if (opaque) {
                        gfx_replacement_alpha_core(rep, rw, rh, p.orig.data(), p.ow, p.oh, p.intensity);
                    } else {
                        /* 1.1.0: its own alpha, its own class (a borrowed
                         * alpha keeps the N64 image's, as in ge_texpack_import) */
                        ge_alpha_class(rep, (uint32_t)rw, (uint32_t)rh, &it->second.alpha_class, &it->second.alpha_mid);
                    }
                }
                const uint32_t fresh = gfx_rapi->new_texture();
                gfx_rapi->select_texture(0, fresh, false);
                g_GfxUploadError = 0;
                gfx_rapi->upload_texture(rep, (uint32_t)rw, (uint32_t)rh);
                any_gl = true;
                texpackFreeReplacement(rep);
                if (g_GfxUploadError != 0) {
                    g_GfxUploadError = 0;
                    gfx_rapi->delete_texture(fresh);
                    drop = true;
                } else {
                    const uint32_t old = it->second.texture_id;
                    gfx_texture_cache.free_texture_ids.push_back(old);
                    it->second.texture_id = fresh;
                    it->second.replaced = true;   /* round 43 */
                    /* no draw state matches 0xFF: the next draw's sampler
                     * latch sets the new texture's filter / wrap / mips */
                    it->second.cms = 0xFF;
                    if (it->second.pins != 0) {
                        roc_retarget_texture(p.key, p.serial, old, fresh);
                    }
                    ++gfx_texpack_hits;
                    done++;
                    bytes += (uint64_t)rw * (uint64_t)rh * 4u;
                    continue; /* landed: not kept */
                }
            }
        }
        if (drop) {
            stale++;
            continue;
        }
        if (keep != k) {
            ge_tp_queue[keep] = std::move(p);
        }
        keep++;
    }
    ge_tp_queue.resize(keep);
    if (any_gl) {
        /* entries changed names (and unit 0 was used for the uploads) */
        rdp.textures_changed[0] = rdp.textures_changed[1] = true;
        rendering_state.textures[0] = rendering_state.textures[1] = nullptr;
        ge_state_serial++;
    }
    gfx_tp_swapped += done;
    gfx_tp_stale += stale;
    const uint64_t us = portProfNow() - t0;
    gfx_tp_pump_us += us;
    if (done) {
        static int verbose = -1;
        if (verbose < 0) {
            const char* e = getenv("GE_TEXPACKLOG");
            verbose = e != NULL && e[0] != '\0' && e[0] != '0';
        }
        static uint32_t lines = 0;
        if (verbose || lines < 40) {
            lines++;
            printf("ge: texpack: frame %u: %u picture%s swapped in (%.1f MB) in %.2f ms, %u waiting\n",
                   (unsigned)num_dls, done, done == 1 ? "" : "s", (double)bytes / (1024.0 * 1024.0),
                   (double)us / 1000.0, (unsigned)ge_tp_queue.size());
        }
    }
}

/* gfx_texture_cache_clear: the entries are gone; texpack starts its
 * decode-ahead requests over (a level change) */
static void gfx_texpack_forget(void) {
    ge_tp_queue.clear();
    texpackCacheCleared();
}

/* ---- Round 37 (docs/port-ios/50-round37-2d-upscale.md): 2D upscale ---------
 * [display] upscale_2d (video.c) = n in 2..4: an N64 texture whose FIRST import
 * comes from a texture rectangle (the HUD, menus, text: s_DrawingRect) is
 * re-made, at the top of the next frame, as the n x n xBR-lv2 picture of its
 * texels (gfx_opengl.cpp gfx_opengl_upscale_*). Same texture name, same cache
 * entry: a bigger picture for the same tile, exactly what a pack replacement
 * is, so the draw path needs nothing new (UVs are normalised by the N64 tile;
 * the shader sizes texels with textureSize). The import uploads the native
 * texels as always and keeps a copy; the GPU pass runs once per texture, at
 * the frame's top, before its clear, so it never splits a frame's render pass
 * (ANGLE-Metal on a tile GPU) and the first frame simply shows the N64 texels.
 * Not upscaled: pack / XBLA / Bean pictures (ge_texpack_import returned before
 * this), the mirror-pillar blood (it follows the 3D path), textures first seen
 * by 3D, and a texture the game rewrites in place (re-imported more than
 * GE_UP2D_REIMPORTS times since the last cache clear: the pass would run every
 * time it changes). Render thread only, like the rest of the cache. */
uint32_t gfx_upscale_2d = 0;
#define GE_UP2D_REIMPORTS 6
struct GeUp2dPending {
    TextureCacheKey key;
    uint32_t serial, texture_id, w, h, n;
    int wrap_s, wrap_t;
    std::vector<uint8_t> rgba;
};
static std::vector<GeUp2dPending> ge_up2d_queue;
static std::unordered_map<TextureCacheKey, uint16_t, TextureCacheKey::Hasher> ge_up2d_imports;
static GeUp2dPending ge_up2d_cur;
static bool ge_up2d_have = false;
static struct GfxRenderingAPI* ge_up2d_real = nullptr;
extern "C" {
uint32_t gfx_upscale_passes = 0;    /* textures upscaled, whole run */
uint64_t gfx_upscale_us = 0;        /* CPU time in the pumps (GL submit), whole run */
uint32_t gfx_upscale_skips = 0;     /* rewritten-in-place textures left native, whole run */
}
static uint32_t ge_up2d_stale = 0;  /* queued entries whose node was gone by the pump */

extern "C" int gfx_opengl_upscale_begin(void);
extern "C" int gfx_opengl_upscale_one(uint32_t dest, const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t n,
                                      int wrap_s, int wrap_t);
extern "C" void gfx_opengl_upscale_end(void);

/* Round 43 (docs/port-ios/60): Austin turned down every glyph scaler (0.0.0.14
 * xBR, 0.0.0.15 ramp, 0.0.0.16 iso-contour), so font glyphs are no longer
 * upscaled: the ROM's glyph is drawn as its own texels, point sampled (0x),
 * while icons and menu art keep xBR at upscale_2d. With the XBLA layer's
 * fonts the glyph is the release's own picture instead (texpack 'g'), which
 * is never upscaled either. Any GE_UP2D_GLYPH* env (A/B, gfx_opengl.cpp
 * up_init) brings the round 37-42 glyph upscale back. */
/* GE_XBLAFONT_FILTER=point (A/B): the release's glyph pictures point sampled
 * like the rest of an iOS 2D layer, instead of bilinear. */
static bool ge_xbla_glyph_linear(void) {
    static int lin = -1;
    if (lin < 0) {
        const char* e = getenv("GE_XBLAFONT_FILTER");
        lin = !(e && e[0] == 'p');
    }
    return lin != 0;
}

static bool ge_up2d_glyphs_on(void) {
    static int on = -1;
    if (on < 0) {
        const char* a = getenv("GE_UP2D_GLYPH");
        const char* b = getenv("GE_UP2D_GLYPHV");
        const char* c = getenv("GE_UP2D_GLYPHT");
        on = (a && a[0]) || (b && b[0]) || (c && c[0]);
        sysLogPrintf(LOG_NOTE, "upscale2d: font glyphs %s", on ? "upscaled (GE_UP2D_GLYPH* A/B)"
                                                                : "not upscaled (point, 0x)");
    }
    return on != 0;
}

/* the importers' upload while a capture is armed: the native texels go up as
 * always, and the last image an import uploads is kept for the pass */
static void ge_up2d_upload(const uint8_t* rgba32_buf, uint32_t width, uint32_t height) {
    ge_up2d_real->upload_texture(rgba32_buf, width, height);
    const uint32_t n = ge_up2d_cur.n;
    const int maxsz = ge_up2d_real->get_max_texture_size ? ge_up2d_real->get_max_texture_size() : 4096;
    if (width == 0 || height == 0 || width > 512 || height > 512
        || (int)(width * n) > maxsz || (int)(height * n) > maxsz) {
        ge_up2d_have = false;
        return;
    }
    ge_up2d_cur.w = width;
    ge_up2d_cur.h = height;
    ge_up2d_cur.rgba.assign(rgba32_buf, rgba32_buf + (size_t)width * height * 4);
    ge_up2d_have = true;
}

/* The pass's edge rule for one axis, as the rect will sample it: the latch's
 * rect clamp (a rect whose UVs stay inside one copy of its tile is clamped
 * even under G_TX_WRAP), else the tile's own mode. */
static int ge_up2d_wrap(uint32_t cm, int32_t uv0, int32_t uv1, int32_t ofs, uint32_t size) {
    if (s_RectUvValid && uv0 - ofs >= -32 && uv1 - ofs <= (int32_t)size * 32 + 32) {
        return 0;
    }
    if (cm & G_TX_CLAMP) return 0;
    if (cm & G_TX_MIRROR) return 2;
    return 1;
}

/* RAII over import_texture's N64 path (after the pack early return): arms the
 * capture when this import qualifies, and on every exit queues what was
 * uploaded for the cache entry the lookup just made. */
struct GeUp2dCapture {
    struct GfxRenderingAPI cap;
    int slot = -1;
    GeUp2dCapture(int i, int tile, const TextureCacheKey& key, bool pack_waiting) {
        /* round 40: pack_waiting = a pack picture is decoding for this entry
         * (GeTpCapture armed); pack pictures are not upscaled */
        if (pack_waiting || gfx_upscale_2d < 2 || !s_DrawingRect || gfx_ge_mirror_pillars
            || rendering_state.textures[i] == nullptr) {
            return;
        }
        if (s_GeTextGlyphs && !ge_up2d_glyphs_on()) {
            /* round 43 (doc 60): font glyphs are not upscaled (point, 0x) */
            return;
        }
        uint16_t& seen = ge_up2d_imports[key];
        if (seen >= GE_UP2D_REIMPORTS) {
            ++gfx_upscale_skips;
            return;
        }
        ++seen;
        const auto& tt = rdp.texture_tile[tile];
        const uint32_t tw = (uint32_t)((tt.lrs - tt.uls + 4) / 4), th = (uint32_t)((tt.lrt - tt.ult + 4) / 4);
        ge_up2d_cur.key = key;
        ge_up2d_cur.n = gfx_upscale_2d > 4 ? 4u : gfx_upscale_2d;
        if (s_GeTextGlyphs) {
            /* a font glyph: transparent past its cell, as the grown glyph rect samples it */
            ge_up2d_cur.wrap_s = ge_up2d_cur.wrap_t = 3;
        } else {
            ge_up2d_cur.wrap_s = ge_up2d_wrap(tt.cms, s_RectUvS0, s_RectUvS1, (int32_t)tt.uls * 8, tw);
            ge_up2d_cur.wrap_t = ge_up2d_wrap(tt.cmt, s_RectUvT0, s_RectUvT1, (int32_t)tt.ult * 8, th);
        }
        ge_up2d_have = false;
        ge_up2d_real = gfx_rapi;
        cap = *gfx_rapi;
        cap.upload_texture = ge_up2d_upload;
        gfx_rapi = &cap;
        slot = i;
    }
    ~GeUp2dCapture() {
        if (slot < 0) {
            return;
        }
        gfx_rapi = ge_up2d_real;
        TextureCacheNode* node = rendering_state.textures[slot];
        if (ge_up2d_have && node != nullptr && node->first == ge_up2d_cur.key && !gfx_tcv_resident(node->second)) {
            ge_up2d_cur.serial = node->second.serial;
            ge_up2d_cur.texture_id = node->second.texture_id;
            ge_up2d_queue.push_back(std::move(ge_up2d_cur));
            ge_up2d_cur = GeUp2dPending();
        }
        ge_up2d_have = false;
    }
};

/* Top of a frame, render thread, before the clear: run the queued passes,
 * oldest first, for up to GE_UP2D_BUDGET_US of this frame (at least one); the
 * rest wait for the next frames, showing their N64 texels meanwhile. Each
 * picture is drawn into a fresh texture name that then replaces the entry's
 * (its old name goes back to the free list): redefining the name the last
 * frame drew made ANGLE-Metal wait for that frame (round 37, doc 50 §3). */
#define GE_UP2D_BUDGET_US 2000
static void gfx_upscale_pump(void) {
    if (ge_up2d_queue.empty()) {
        return;
    }
    const uint64_t t0 = portProfNow();
    unsigned done = 0, stale = 0, n = 0;
    size_t used = 0;
    uint64_t bytes = 0;
    if (gfx_opengl_upscale_begin()) {
        for (; used < ge_up2d_queue.size(); used++) {
            if (used > 0 && portProfNow() - t0 >= GE_UP2D_BUDGET_US) {
                break;
            }
            GeUp2dPending& p = ge_up2d_queue[used];
            TextureCacheMap::iterator it = gfx_texture_cache.map.find(p.key);
            if (it == gfx_texture_cache.map.end() || it->second.serial != p.serial
                || it->second.texture_id != p.texture_id || gfx_tcv_resident(it->second)
                || it->second.pins != 0) {
                /* gone, renamed, or held by a retained list (its snapshot
                 * names the old texture): left native */
                stale++;
                continue;
            }
            const uint32_t fresh = gfx_rapi->new_texture();
            if (gfx_opengl_upscale_one(fresh, p.rgba.data(), p.w, p.h, p.n, p.wrap_s, p.wrap_t)) {
                gfx_texture_cache.free_texture_ids.push_back(it->second.texture_id);
                it->second.texture_id = fresh;
                it->second.upscale = (uint8_t)p.n;
                /* no draw state matches 0xFF: the next draw's sampler latch
                 * sets the new texture's filter / wrap / mips */
                it->second.cms = 0xFF;
                done++;
                n = p.n;
                bytes += (uint64_t)p.w * p.h * p.n * p.n * 4u;
            } else {
                gfx_rapi->delete_texture(fresh);
            }
        }
        gfx_opengl_upscale_end();
        /* entries changed names: both slots re-bind through the cache */
        rdp.textures_changed[0] = rdp.textures_changed[1] = true;
        rendering_state.textures[0] = rendering_state.textures[1] = nullptr;
        ge_state_serial++;
    } else {
        used = ge_up2d_queue.size();
    }
    ge_up2d_queue.erase(ge_up2d_queue.begin(), ge_up2d_queue.begin() + (ptrdiff_t)used);
    const uint64_t us = portProfNow() - t0;
    gfx_upscale_passes += done;
    gfx_upscale_us += us;
    ge_up2d_stale += stale;
    printf("ge: upscale2d: frame %u: %u texture%s x%u xBR (%.2f MB) in %.2f ms, %u waiting; %u total, %u stale, %u rewritten left native\n",
           (unsigned)num_dls, done, done == 1 ? "" : "s", n, (double)bytes / (1024.0 * 1024.0), (double)us / 1000.0,
           (unsigned)ge_up2d_queue.size(), (unsigned)gfx_upscale_passes, (unsigned)ge_up2d_stale, (unsigned)gfx_upscale_skips);
}

/* gfx_texture_cache_clear: the entries are gone, and a level's textures start
 * their re-import count again */
static void gfx_upscale_forget(void) {
    ge_up2d_queue.clear();
    ge_up2d_imports.clear();
}
#endif /* PLATFORM_64BIT: round 11 texpack helpers */
