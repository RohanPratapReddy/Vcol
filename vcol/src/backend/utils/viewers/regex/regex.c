/* regex.c: see regex.h. Part of vcol.c. The engine alone needs nothing of Vcol but edit_xmalloc, edit_xcalloc, edit_xrealloc and cpu_can, and the tasks of workers.h for vcol_regex_each with threads */
#include "regex.h"
#define RGX_HAS_AVX2 cpu_can(CPU_AVX2)
#define rgx_cores() ((uint32_t)cpus_allowed())
#include "engine/unicode.c"                                           /* tables */
#include "engine/chars.c"                                             /* characters of UTF-8, UTF-16 and bytes */
#include "engine/sets.c"                                              /* sets of characters */
#include "engine/parse.c"                                             /* pattern -> tree */
#include "engine/program.c"                                           /* tree -> program, classes, fixed bytes */
#include "engine/skip.c"                                              /* 32 bytes at a time */
#include "engine/run.c"                                               /* the search */

/* what helps to search with a program that is there */
static void rgx_ready(VcolRegex *re, const RgxParse *q, uint32_t top) {
    re->in_line = re->enc < 2;
    for (uint32_t g = 0; g <= re->naround; g++) for (uint32_t k = 0; k < (g ? re->around[g - 1].p.n : re->go.n) && re->in_line; k++) {
        const RgxIns *i = g ? &re->around[g - 1].p.i[k] : &re->go.i[k];
        if ((i->op == RGO_SET || i->op == RGO_COUNT) && rgx_in(re, i->set, re->low['\n'])) re->in_line = 0;
        if (i->op == RGO_LOOK && i->kind == RGL_END && re->in_line) re->in_line = 2;
    }
    rgx_sides(re); rgx_lits(re, q, top); rgx_firsts(re);
}
static VcolRegex *rgx_make(const char *const *pattern, const uint64_t *n, uint32_t count, uint32_t flags, VcolRegexErr *err) {
    VcolRegexErr own; if (!err) err = &own;
    memset(err, 0, sizeof *err); RgxParse q; memset(&q, 0, sizeof q); q.err = err; q.name = (char **)edit_xcalloc(sizeof *q.name * 8); q.cname = 8;
    const int enc = flags & (VCOL_RX_BYTES | VCOL_RX_HEX) ? 1 : flags & VCOL_RX_UTF16LE ? 2 : flags & VCOL_RX_UTF16BE ? 3 : 0;
    VcolRegex *re = NULL; uint32_t top = 0, last = 0; (void)rgx_node(&q, RGN_EMPTY, 0, 0);      /* number 0 is none */
    if (!count || count > 100000) { err->code = VCOL_RX_BAD; snprintf(err->text, sizeof err->text, "no pattern, or too many"); goto out; }
    for (uint32_t k = 0; k < count; k++) { const uint32_t a = rgx_whole(&q, pattern[k], n[k], flags, k); if (q.bad) goto out; if (last) q.node[last].next = a; else top = a; last = a; }
    if (count > 1) top = rgx_node(&q, RGN_ALT, 0, top);
    for (uint32_t k = 1, had = q.n; k < had; k++) if (q.node[k].t == RGN_LOOK && q.node[k].a >= RGL_LINE && q.node[k].a <= RGL_LINE_END_CR) {      /* \n and \r have to be told from all others */
        for (uint32_t c = 10; c < 14; c += 3) { RgxSet s = {NULL, 0, 0}; rgx_set_add(&s, c, c); (void)rgx_intern(&q, &s); free(s.r); }
        break;
    }
    uint32_t any = 0; const int stays = q.bad ? 0 : rgx_no_ends(&q); if (q.refs) { RgxSet s = {NULL, 0, 0}; if (stays) rgx_set_add(&s, 10, 10); rgx_set_tidy(&s); rgx_set_not(&s, enc == 1); any = rgx_intern(&q, &s); free(s.r); }
    if (q.bad) goto out;
    re = (VcolRegex *)edit_xcalloc(sizeof *re); re->enc = enc; re->flags = flags; re->npattern = count; re->ngroup = q.ngroup; re->name = q.name; q.name = NULL;
    const int rich = rgx_rich_make(re, &q, top, any);                 /* 0: nothing of that, 1: done, -1: too large */
    if (rich < 0 || (!rich && (!rgx_program(&q, top, 0, RGX_STRICT, 0, &re->go) || !rgx_program(&q, top, 1, RGX_STRICT, 0, &re->back))) || !rgx_classes(re, &q)) {
        err->code = VCOL_RX_LARGE; snprintf(err->text, sizeof err->text, "the pattern is too large: a repeat of more than one character is written out, up to %u steps%s", RGX_STEPS, rich < 0 ? "; and at most 32 looks ahead and behind" : ""); vcol_regex_free(re); re = NULL; goto out;
    }
    rgx_ready(re, &q, top); if (re->loose) { rgx_classes(re->loose, &q); rgx_ready(re->loose, &q, top); }
out:
    for (uint32_t k = 1; q.name && k <= q.ngroup; k++) free(q.name[k]);
    free(q.name); free(q.node); free(q.range); free(q.set); free(q.hash); return re;
}
VcolRegex *vcol_regex_many(const char *const *patterns, const uint64_t *n, uint32_t count, uint32_t flags, VcolRegexErr *err) { return rgx_make(patterns, n, count, flags, err); }
VcolRegex *vcol_regex_new(const char *pattern, uint64_t n, uint32_t flags, VcolRegexErr *err) { return rgx_make(&pattern, &n, 1, flags, err); }
void vcol_regex_free(VcolRegex *re) {
    if (!re) return;
    for (uint32_t k = 1; re->name && k <= re->ngroup; k++) free(re->name[k]);
    free(re->name); free(re->go.i); free(re->back.i); free(re->full.i); for (uint32_t k = 0; k < re->naround; k++) free(re->around[k].p.i);
    free(re->around); free(re->ref); free(re->dirty); vcol_regex_free(re->loose); free(re->member); free(re->page); free(re->block); free(re->side); free(re);
}
uint32_t vcol_regex_groups(const VcolRegex *re) { return re->ngroup; }
const char *vcol_regex_name(const VcolRegex *re, uint32_t group) { return group && group <= re->ngroup ? re->name[group] : NULL; }
int64_t vcol_regex_group(const VcolRegex *re, const char *name, size_t n) { for (uint32_t k = 1; k <= re->ngroup; k++) if (re->name[k] && strlen(re->name[k]) == n && !memcmp(re->name[k], name, n)) return k; return -1; }
int vcol_regex_in_line(const VcolRegex *re) { return re->in_line == 1; }

#include "engine/each.c"                                              /* texts of any length, with threads */
#ifdef VCOL_H
#include "search.c"                                                   /* files, archives, file systems, tables, versions */
#endif
