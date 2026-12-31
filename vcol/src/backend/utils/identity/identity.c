/* identity.c: identity.h says what it is for */
static void idt_hex(WJBuf *o, const char *key, const uint8_t *p, uint32_t n, int is) {
    char h[2 * VCOL_UID_LEN + 1]; vu_f(o, ",\"%s\":", key); if (is) { qv_hex(p, n, h); vu_q(o, h); } else vu_s(o, "null");
}
static int idt_show(const char *path, WJBuf *out, char *err, size_t errlen) {
    static const char *const kind[] = {"data", "programs", "history", "pages", "config", "package", "part", "partitions", "versions", "archive", "branches", "files", "log"}; uint8_t h[HDR_READ];
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY); if (fd < 0) return VU_SYS(path);
    int is = hdr_get_any(fd, h); if (!is && vcol_hdr_magic_ok(h) && h[VCOL_OFF_SORT] >= VCOL_SORT_CONFIG && h[VCOL_OFF_SORT] < VCOL_SORT_PARTS) is = 1;      /* these say themselves how large they are */
    v9_close_fd(fd); if (is < 0) return VU_SYS(path);
    if (!is || h[VCOL_OFF_SORT] >= sizeof kind / sizeof *kind) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: this is no Vcol file, or all of it is encrypted", path);
    const int sort = h[VCOL_OFF_SORT], uid = vcol_hdr_ident(h), of = uid && vcol_hdr_beside(h) && !vcf_no_uid(h + VCOL_OFF_OF), placed = vcol_hdr_placed(h);
    vu_s(out, "{\"path\":"); vu_q(out, path); vu_s(out, ",\"kind\":"); vu_q(out, placed ? h[VCOL_OFF_STATE] & VCOL_S_VERSION ? "version" : "partition" : kind[sort]);
    idt_hex(out, "uid", h + VCOL_OFF_UID, VCOL_UID_LEN, uid); idt_hex(out, "of", h + VCOL_OFF_OF, VCOL_UID_LEN, of); idt_hex(out, "member", h + vcol_hdr_id_at(h), VCOL_PART_ID_LEN, placed); vu_s(out, "}"); return VU_OK;
}
int vcol_identity(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    LpOpt o; int rc = lp_open(&o, ask, n, " do path ", err, errlen); const char *what = rc ? NULL : lp_text(&o, "do"), *path = rc ? NULL : lp_text(&o, "path"); if (!rc) rc = o.rc;
    if (!rc && (!path || !*path)) rc = lp_bad(&o, "path", "given");
    if (!rc && what && !strcmp(what, "new")) rc = id_new(path, err, errlen); else if (!rc && what && strcmp(what, "show")) rc = lp_bad(&o, "do", "show or new");
    if (!rc) rc = idt_show(path, out, err, errlen);
    lp_close(&o); return rc;
}
