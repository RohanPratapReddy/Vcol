/* ffmpeg.c: one filter of the user's ffmpeg on one picture or sound, in formulas and SQL: =FFMPEG.FILTER([photo], "hue", "s=0.5"), SELECT ffmpeg.filter(photo, 'hflip') FROM shots
 * (.dmp/design/addon-office-ffmpeg.md section 3). vcol.c includes it behind utils/viewers/external; db/sql/query.c calls vho_call.
 * The filter and its options are checked in Rust (programs.rs) against a list of filters that touch nothing but what they are given; ffmpeg runs behind the locks of utils/addons/work.c.
 * A picture comes back as PNG, a sound as WAV. One process per value */
static const char *vho_sniff(const uint8_t *p, uint64_t n, int *sound) {      /* a name whose ending ffmpeg's way of reading takes */
    *sound = 0;
    if (n >= 8 && !memcmp(p, "\x89PNG", 4)) return "input.png";
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8) return "input.jpg";
    if (n >= 2 && p[0] == 'B' && p[1] == 'M') return "input.bmp";
    if (n >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4)) return "input.webp";
    if (n >= 4 && (!memcmp(p, "II*\0", 4) || !memcmp(p, "MM\0*", 4))) return "input.tif";
    if (n >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WAVE", 4)) { *sound = 1; return "input.wav"; }
    if (n >= 4 && !memcmp(p, "fLaC", 4)) { *sound = 1; return "input.flac"; }
    return NULL;
}
static int vho_ffmpeg(XCtx *c, uint32_t na, const XVal *args, const uint8_t *use, uint64_t rows, XMem *m, XVal *res, const char **why) {
    char *prog = NULL; int rc; static const char *const audio = " volume atempo highpass lowpass bandpass aecho areverse afade dynaudnorm loudnorm equalizer bass treble silenceremove aresample ";
    if (na < 2 || na > 3) return x_no(c, VU_E_ARG, "FFMPEG.FILTER takes a picture or sound, the name of a filter and its options");
    if ((rc = xtn_use(&ffm_kind, &prog, c->err, c->errlen))) { c->code = rc; return -1; }
    for (uint64_t k = 0; k < rows && !rc; k++) {
        res[k] = xv_null(); why[k] = NULL; if (!use[k]) continue;
        const XVal *v = &args[k * na]; XVal name, opt; char *filter = NULL, e[300], look[64]; int sound = 0;
        if (v->t != XV_BYTES && v->t != XV_TEXT) { rc = x_no(c, VU_E_ARG, "FFMPEG.FILTER takes the bytes of a picture or sound"); break; }
        if (x_text(c, &args[k * na + 1], &name) || (na > 2 && args[k * na + 2].t != XV_NULL && x_text(c, &args[k * na + 2], &opt))) { rc = -1; break; }
        char *nm = vu_dup(name.v.p, (size_t)name.n), *op = na > 2 && args[k * na + 2].t != XV_NULL ? vu_dup(opt.v.p, (size_t)opt.n) : NULL; const int bad = vcol_addon_program_check(2, nm, op, &filter, e, sizeof e);
        snprintf(look, sizeof look, " %s ", nm); const int af = strstr(audio, look) != NULL; free(nm); free(op);
        if (bad) { rc = x_no(c, VU_E_ARG, "%s", e); break; }
        const char *file = vho_sniff(v->v.p, v->n, &sound);
        if (!file) { vcol_addon_free(filter); why[k] = "FFMPEG.FILTER knows this kind of picture or sound not: PNG, JPEG, BMP, WebP, TIFF, WAV, FLAC"; continue; }
        if (sound != af) { vcol_addon_free(filter); why[k] = af ? "a filter for sound, given a picture" : "a filter for pictures, given a sound"; continue; }
        XtnRoom r; char *in = NULL, *out = NULL;
        if ((rc = xtn_enter(&r, c->err, c->errlen))) { vcol_addon_free(filter); break; }
        in = xtn_at(&r, "in", file); out = xtn_at(&r, "out", sound ? "result.wav" : "result.png");
        if (!(rc = vu_put_file(in, v->v.p, v->n, VU_CREATE, 0, c->err, c->errlen))) {
            XtnArgs a; XtnRun w; memset(&a, 0, sizeof a); memset(&w, 0, sizeof w); w.limit_ms = 300000;
            xtn_args(&a, (const char *const[]){prog, "-hide_banner", "-nostdin", "-nostats", "-v", "error", "-y", NULL}); ffm_input(&a, &w, in);
            xtn_args(&a, (const char *const[]){sound ? "-af" : "-vf", filter, NULL});
            if (!sound) xtn_args(&a, (const char *const[]){"-frames:v", "1", "-c:v", "png", "-f", "image2", NULL}); else xtn_args(&a, (const char *const[]){"-c:a", "pcm_s16le", "-f", "wav", NULL});
            xtn_mine(&a, vu_join("file:", xtn_plain(out)));
            char ee[400]; const int ran = xtn_run(&r, "FFmpeg", a.v, &w, ee, sizeof ee); xtn_args_free(&a);
            uint8_t *p = NULL; uint64_t n = 0;
            if (ran) { char *t = (char *)xm_get(m, strlen(ee) + 1); if (t) { strcpy(t, ee); why[k] = t; } }
            else if (!(rc = vu_get_file(out, 512u << 20, &p, &n, c->err, c->errlen))) { uint8_t *z = (uint8_t *)xm_get(m, n + 1); if (!z) rc = x_no(c, VU_E_LIMIT, "the command needs more memory than it may use"); else { memcpy(z, p, (size_t)n); res[k] = xv_bytes(XV_BYTES, z, n); } }
            free(p);
        }
        vcol_addon_free(filter); free(in); free(out); xtn_leave(&r);
    }
    free(prog);
    if (rc && !c->code) c->code = rc;
    return rc ? -1 : 0;
}
/* the one door for db/sql/query.c. host 1 office (fn: the name of Calc), 2 ffmpeg */
static int vho_call(XCtx *c, int host, const char *fn, uint32_t na, const XVal *args, const uint8_t *use, uint64_t rows, XMem *m, XVal *res, const char **why) {
    return host == 1 ? vho_office(c, fn, na, args, use, rows, m, res, why) : vho_ffmpeg(c, na, args, use, rows, m, res, why);
}
/* may this host be used in formulas: its program is linked, and "functions" stands in its "for" (the second yes). 0, or why not */
static int vho_ready(int host, char *err, size_t errlen) {
    char *dir = NULL, *p = NULL, e[300]; int state = 0, rc = xtn_settings(&dir, err, errlen); const char *entry = host == 1 ? "office" : "ffmpeg";
    if (!rc && vcol_addon_program(dir, entry, "functions", &state, &p, e, sizeof e)) rc = vu_fail(err, errlen, VU_E_DATA, "%s", e);
    vcol_addon_free(p); free(dir); if (rc) return rc;
    if (state != 1) return vu_fail(err, errlen, VU_E_ARG, "%s needs the %s of this computer for formulas. Whoever has it links it (vcol external link %s) and adds \"functions\" to its \"for\" in config/addon.json, then: vcol addon sync", host == 1 ? "OFFICE.." : "FFMPEG.FILTER", host == 1 ? "LibreOffice" : "ffmpeg", host == 1 ? "libreoffice" : "ffmpeg");
    return VU_OK;
}
