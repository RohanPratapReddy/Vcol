/* race.h: for test builds (VCOL_LOG_RACE): a handle that belongs to one thread at a time (W5Many, Vdb) is marked while a call is inside it. A second thread that enters
 * meanwhile is a real mistake of the caller and is reported with both places. Races on single variables are for the thread sanitizer.
 *
 *     struct Vdb { ...; VCOL_OWNER_FIELD };      VCOL_ENTER(&d->owner, "Vdb");  ...  VCOL_LEAVE(&d->owner);      on every way out of the function
 */
#ifndef VCOL_LOG_RACE_H
#define VCOL_LOG_RACE_H
#include "../logging.h"
#ifdef VCOL_LOG_RACE
typedef struct { const char *file; uint32_t line; } vcol_owner_at;
typedef struct { uint64_t who; uint32_t depth; const vcol_owner_at *at; } vcol_owner;      /* all 0: nobody is inside */
int vcol_owner_enter(vcol_owner *o, const char *what, const vcol_owner_at *at);            /* 1: fine, 0: another thread is inside, which was reported */
void vcol_owner_leave(vcol_owner *o);
uint64_t vcol_owner_mistakes(void);
void vcol_owners_report(WJBuf *out);                                   /* JSON: how many, and the places of the last ones */
#define VCOL_OWNER_FIELD vcol_owner owner;
#define VCOL_ENTER(o, what) do { static const vcol_owner_at at_ = {__FILE__, __LINE__}; vcol_owner_enter(o, what, &at_); } while (0)
#define VCOL_LEAVE(o) vcol_owner_leave(o)
#else
#define VCOL_OWNER_FIELD
#define VCOL_ENTER(o, what) ((void)0)
#define VCOL_LEAVE(o) ((void)0)
#endif
#endif
