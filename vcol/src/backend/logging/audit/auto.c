/* auto.c: the audit trail of the process: one file that the library writes to by itself (see audit.h). hooks.h calls vaud_call after a call of a program that changed something.
 *
 * vaud_own.lock is held while an event is written, so the file is never closed under a writer. While it is held, vlog_inside is set: nothing in here is logged or audited.
 * An event of the library that cannot be written changes no result: the change has happened. It is counted, told on stderr and in the log once until it works again, and the
 * next event that can be written has one before it that says how many are missing ("audit.missed"). */
#include "audit.h"
#include "../data/data.h"
#include "../sinks/sink.h"

int vlog_auditing;                                                     /* 0: off, 1: on, 2: on, but there is no file: every event is missed */
static struct { pthread_mutex_t lock; vcol_audit *a; char actor[256]; const char *why; int told; uint64_t unsaid, events, missed; } vaud_own = {.lock = PTHREAD_MUTEX_INITIALIZER};
static _Thread_local char vaud_who[256];
static void vlog_watch_forks(void);                                    /* logging.c */

/* what a function of the library does, for those that change, sign, encrypt or hand out data */
static const struct { const char *func, *action; } vaud_actions[] = {
    {"w5_write", "table.write"}, {"w5_append", "table.append"}, {"w5_append_columns", "table.append_columns"}, {"w5_update_rows", "table.update"}, {"w5_update", "table.update"},
    {"w5_delete_rows", "table.delete"}, {"w5_delete", "table.delete"}, {"w5_upsert", "table.upsert"}, {"w5_apply", "table.apply"}, {"w5_drop_columns", "table.drop_columns"},
    {"w5_rename_column", "table.rename_column"}, {"w5_compact", "table.compact"}, {"commit", "table.commit"}, {"fold", "table.fold"}, {"w5_versions_pack", "table.versions_pack"},
    {"w5_versions_drop", "table.versions_drop"}, {"w5_restore", "table.restore"}, {"w5_dump", "table.export"},
    {"w5_sign", "file.sign"}, {"w5_sign_inside", "file.sign"}, {"w5_sign_remove", "file.sign_remove"}, {"w5_seal", "file.encrypt"}, {"w5_unseal", "file.decrypt"}, {"vsl_seal", "file.seal"}, {"vsl_unseal", "file.unseal"},
    {"vdb_init", "db.init"}, {"vdb_change", "db.change"}, {"vdb_commit", "db.commit"}, {"vdb_fold", "db.fold"}, {"vdb_vacuum", "db.vacuum"}, {"vdb_create", "db.table_create"},
    {"vdb_alter", "db.table_alter"}, {"vdb_storage", "db.table_storage"}, {"vdb_drop", "db.table_drop"}, {"vdb_rename", "db.table_rename"}, {"vdb_rename_column", "db.column_rename"},
    {"vdb_note_set", "db.note"}, {"vdb_db_create", "db.create"}, {"vdb_db_drop", "db.drop"}, {"vdb_db_rename", "db.rename"}, {"vdb_db_attach", "db.attach"}, {"vdb_db_detach", "db.detach"},
    {"vdb_backup", "db.backup"}, {"vdb_import", "db.import"}, {"vdb_export", "db.export"}, {"vdb_to_plain", "db.table_export"}};
static const char *vaud_action(const char *func) {                     /* NULL: nothing that is written down */
    for (size_t k = 0; k < sizeof vaud_actions / sizeof vaud_actions[0]; k++) if (!strcmp(vaud_actions[k].func, func)) return vaud_actions[k].action;
    return NULL;
}

static void vaud_user(char *out, size_t cap) {                         /* the program knows who it works for; this is only who runs it */
#ifdef _WIN32
    wchar_t w[128];
    DWORD n = 128;
    if (GetUserNameW(w, &n) && WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0) return;
    snprintf(out, cap, "unknown");
#else
    snprintf(out, cap, "uid:%lu", (unsigned long)getuid());
#endif
}
/* with vaud_own.lock and vlog_inside. Says first what is missing */
static int vaud_own_put(const char *actor, const char *action, const char *resource, int outcome, const vcol_kv *kv, uint32_t n, char *err, size_t errlen) {
    vcol_audit *a = vaud_own.a;
    if (!a) return vlog_say(err, errlen, VU_E_IO, "%s", vaud_own.why ? vaud_own.why : "no audit file is open");
    if (vaud_own.unsaid) {
        vcol_kv m = {"events", VCOL_KV_U64, {.u = vaud_own.unsaid}};
        int rc = vcol_audit_log(a, "vcol", "audit.missed", a->path, VCOL_AUDIT_ERROR, &m, 1, err, errlen);
        if (rc) return rc;
        vaud_own.unsaid = 0;
    }
    if (!action) return 0;
    int rc = vcol_audit_log(a, actor && *actor ? actor : vaud_who[0] ? vaud_who : vaud_own.actor, action, resource, outcome, kv, n, err, errlen);
    if (!rc) __atomic_fetch_add(&vaud_own.events, 1, __ATOMIC_RELAXED);
    return rc;
}
/* an event of the library itself */
static void vaud_call(const char *action, int sub, const char *path, uint64_t rows, int rc) {
    if (vlog_inside) return;
    int e = errno, bad = 0, tell = 0;
    char why[400] = "";
    vcol_kv kv[3];
    uint32_t n = 0;
    kv[n++] = (vcol_kv){"through", VCOL_KV_STR, {.s = vcol_log_subsystem_name(sub)}};
    if (rc >= 0 && rows) kv[n++] = (vcol_kv){"rows", VCOL_KV_U64, {.u = rows}};
    if (rc < 0) kv[n++] = (vcol_kv){"code", VCOL_KV_STR, {.s = vu_error_name(rc)}};
    vlog_inside = 1;
    pthread_mutex_lock(&vaud_own.lock);
    if (vlog_auditing) {                                               /* else it was stopped while the call ran */
        bad = vaud_own_put(NULL, action, path, rc >= 0 ? VCOL_AUDIT_OK : rc == VU_E_PERM ? VCOL_AUDIT_DENIED : VCOL_AUDIT_ERROR, kv, n, why, sizeof why);
        if (bad) { __atomic_fetch_add(&vaud_own.missed, 1, __ATOMIC_RELAXED); vaud_own.unsaid++; tell = !vaud_own.told; }
        vaud_own.told = bad != 0;
    }
    pthread_mutex_unlock(&vaud_own.lock);
    vlog_inside = 0;
    if (tell) {
        fprintf(stderr, "vcol: changes are missing in the audit trail: %s\n", why);
        VCOL_LOG_ERROR(VCOL_SUB_LOG, "changes are missing in the audit trail (%s)", vu_error_name(bad));
    }
    errno = e;
}

/* with vlog_inside */
static int vaud_start(const char *path, const char *key, const char *password, const char *actor, char *err, size_t errlen) {
    if (actor && strlen(actor) >= sizeof vaud_own.actor) return vlog_say(err, errlen, VU_E_ARG, "the name of an actor has at most %d bytes", (int)sizeof vaud_own.actor - 1);
    int rc;
    vlog_watch_forks();
    pthread_mutex_lock(&vaud_own.lock);
    if (vaud_own.a) rc = vlog_say(err, errlen, VU_E_EXISTS, "the audit trail of this process is %s already", vaud_own.a->path);
    else if (!(rc = vcol_audit_open(path, key, password, &vaud_own.a, err, errlen))) {
        if (actor && *actor) snprintf(vaud_own.actor, sizeof vaud_own.actor, "%s", actor); else vaud_user(vaud_own.actor, sizeof vaud_own.actor);
        vaud_own.told = 0; vaud_own.why = NULL;
        __atomic_store_n(&vlog_auditing, 1, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&vaud_own.lock);
    return rc;
}
int vcol_audit_start(const char *path, const char *key, const char *password, const char *actor, char *err, size_t errlen) {
#ifdef VCOL_NO_LOGGING
    (void)path; (void)key; (void)password; (void)actor;
    return vlog_say(err, errlen, VU_E_UNSUPPORTED, "this library was built without logging, so it cannot write down what it does");
#else
    if (vlog_inside) return vlog_say(err, errlen, VU_E_BUSY, "an output of the log cannot start the audit trail");
    vcol_log_from_env();                                               /* VCOL_AUDIT was there first */
    vlog_inside = 1;
    int rc = vaud_start(path, key, password, actor, err, errlen);
    vlog_inside = 0;
    return rc;
#endif
}
int vcol_audit_stop(char *err, size_t errlen) {
    if (vlog_inside) return vlog_say(err, errlen, VU_E_BUSY, "an output of the log cannot stop the audit trail");
    vlog_inside = 1;
    pthread_mutex_lock(&vaud_own.lock);
    vcol_audit *a = vaud_own.a;
    uint64_t gone = vaud_own.unsaid;
    __atomic_store_n(&vlog_auditing, 0, __ATOMIC_RELEASE);
    if (a && gone) (void)vaud_own_put(NULL, NULL, NULL, 0, NULL, 0, NULL, 0);      /* perhaps the disk has room again */
    vaud_own.a = NULL; vaud_own.unsaid = 0; vaud_own.told = 0; vaud_own.why = NULL;
    int rc = vcol_audit_close(a, err, errlen);
    if (!rc && gone) rc = vlog_say(err, errlen, VU_E_IO, "%llu events could not be written", (unsigned long long)gone);
    pthread_mutex_unlock(&vaud_own.lock);
    vlog_inside = 0;
    return rc;
}
int vcol_audit_event(const char *actor, const char *action, const char *resource, int outcome, const vcol_kv *meta, uint32_t n, char *err, size_t errlen) {
    if (vlog_inside) return vlog_say(err, errlen, VU_E_BUSY, "an output of the log cannot write to the audit trail");
    if (!action || !*action) return vlog_say(err, errlen, VU_E_ARG, "an event needs an action");
    vcol_log_from_env();
    vlog_inside = 1;
    pthread_mutex_lock(&vaud_own.lock);
    int rc = vlog_auditing ? vaud_own_put(actor, action, resource, outcome, meta, n, err, errlen) : vlog_say(err, errlen, VU_E_ARG, "the audit trail does not run: call vcol_audit_start first");
    pthread_mutex_unlock(&vaud_own.lock);
    vlog_inside = 0;
    return rc;
}
int vcol_audit_sign(WJBuf *out, char *err, size_t errlen) {
    if (vlog_inside) return vlog_say(err, errlen, VU_E_BUSY, "an output of the log cannot write to the audit trail");
    vlog_inside = 1;
    pthread_mutex_lock(&vaud_own.lock);
    int rc = vaud_own.a ? vcol_audit_mark(vaud_own.a, out, err, errlen) : vlog_say(err, errlen, VU_E_ARG, "no audit file is open");
    pthread_mutex_unlock(&vaud_own.lock);
    vlog_inside = 0;
    return rc;
}
int vcol_audit_actor(const char *actor) {
    if (actor && strlen(actor) >= sizeof vaud_who) return VU_E_ARG;
    if (actor) snprintf(vaud_who, sizeof vaud_who, "%s", actor); else vaud_who[0] = 0;
    return 0;
}
int vcol_audit_running(uint64_t *events, uint64_t *missed) {
    if (events) *events = __atomic_load_n(&vaud_own.events, __ATOMIC_RELAXED);
    if (missed) *missed = __atomic_load_n(&vaud_own.missed, __ATOMIC_RELAXED);
    return __atomic_load_n(&vlog_auditing, __ATOMIC_RELAXED);
}

#ifndef _WIN32
/* in the child of a fork: the file belongs to the parent. Its descriptors are closed, or the child would keep the lock after the parent has ended. Only stores and close() here.
 * The changes of the child are missed, and that is told, until it calls vcol_audit_start with a file of its own */
static void vaud_forked(void) {
    static const pthread_mutex_t fresh = PTHREAD_MUTEX_INITIALIZER;
    memcpy(&vaud_own.lock, &fresh, sizeof fresh);
    if (!vlog_auditing) return;
    if (vaud_own.a) { v9_close_fd(vaud_own.a->fd); v9_close_fd(vaud_own.a->lock_fd); vaud_own.a = NULL; }
    vaud_own.why = "this process was forked from the one that writes the audit file; call vcol_audit_start in it";
    vaud_own.told = 0; vaud_own.unsaid = 0;
    vlog_auditing = 2;
}
#endif
/* VCOL_AUDIT=<file>, VCOL_AUDIT_KEY=<private key without a password>, VCOL_AUDIT_ACTOR=<name>. With vlog_inside, once in a process */
static void vaud_from_env(void) {
    char why[400] = "";
    const char *path = vlog_env("VCOL_AUDIT");
    if (!path || __atomic_load_n(&vlog_auditing, __ATOMIC_RELAXED)) return;
    int rc = vaud_start(path, vlog_env("VCOL_AUDIT_KEY"), NULL, vlog_env("VCOL_AUDIT_ACTOR"), why, sizeof why);
    if (!rc || rc == VU_E_EXISTS) return;
    fprintf(stderr, "vcol: VCOL_AUDIT: %s. Changes are missing in the audit trail\n", why);
    pthread_mutex_lock(&vaud_own.lock);
    if (!vaud_own.a) { vaud_own.why = "the file of VCOL_AUDIT could not be opened"; vaud_own.told = 1; __atomic_store_n(&vlog_auditing, 2, __ATOMIC_RELEASE); }
    pthread_mutex_unlock(&vaud_own.lock);
}
/* the file it writes to; free(), NULL: none */
static char *vaud_where(void) {
    pthread_mutex_lock(&vaud_own.lock); char *p = NULL; const char *s = vaud_own.a ? vaud_own.a->path : NULL; if (s && (p = (char *)malloc(strlen(s) + 1))) strcpy(p, s);
    pthread_mutex_unlock(&vaud_own.lock); return p;
}
