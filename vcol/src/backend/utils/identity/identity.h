/* identity.h: the uid of a file: which file it is, whatever is written into it and whatever it is called (SPEC.md 19.2) */
#ifndef VCOL_IDENTITY_H
#define VCOL_IDENTITY_H
/* ask, a JSON object: {"path": FILE, "do": "show"} -> {"path","kind","uid","of","member"}: uid: 128 hex digits, null: a file from before there were uids. kind: data, partition, version, programs, pages, history, config, package,
 * part, partitions, versions, archive, branches, files, log. of: the uid of the data that a file beside them speaks about. member: which file of a set of partitions, or which version it is, 64 hex digits.
 * {"do": "new"}: it becomes a file of its own: a new uid, and what belongs to it in Config.vcol is copied. For one of two copies made by hand. The same answer. -> 0 or VU_E_ */
int vcol_identity(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#endif
