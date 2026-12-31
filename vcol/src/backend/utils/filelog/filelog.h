/* filelog.h: the log of one file, beside it as NAME.vcol.log (SPEC.md 20.17): what was done with it and how that went: opened, commands that ran, saved, slow, refused, failed. The history (utils/history) says who changed what, the
 * audit trail (logging/audit) is for proofs, the log of a program (logging) is about all of its files.
 *
 * It is off until somebody switches it on for a file. Never in it: values of cells, texts of commands, passwords, keys, addresses, messages of errors: these may quote such things. An error is there with its code.
 * A task in the background writes it, 5 seconds after an event at the latest, at once after an error: no change waits for it, and one that cannot be written is a line in the log of the program, never an error.
 * What was not written yet when a program dies is lost. It holds 16 MiB and 30 days, then the oldest go. */
#ifndef VCOL_FILELOG_H
#define VCOL_FILELOG_H
/* one command as JSON, one answer as JSON, for the program ("vcol log") and the task "filelog"
 * do       options besides path                             answer
 *   state                                                   {"on","exists","records","blocks","bytes","first","last"}
 *   on | off                                                the state. off: what is there stays
 *   list   [limit level from to]                            {"records":[{"number","time","level","code","event",..}],"whole"}: the newest first. limit: 100, at most 10000. level: at least this one: info, warning, error.
 *                                                           from, to: ms since 1970. whole false: damaged, only what stands before the damage
 *   discard                                                 {"on":false,"exists":false}: it is gone, and off
 *   flush                                                   the state, when all that this program knows is written */
int vcol_filelog(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#endif
