/* statemachine.h: state machines as values of a column (SPEC 19.18). The code is statemachine.c, a part of vcol.c.
 * A machine is its definition: states, transitions, events, functions, variables. Machines that run, and their history, are ordinary tables.
 * Functions are names. Nothing here calls them, and nothing read from a file is ever run: w5sm_next and w5sm_go only say what the definition says. */
#ifndef VCOL_STATEMACHINE_H
#define VCOL_STATEMACHINE_H
#include "../graphs/graph.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { W5SM_STATES, W5SM_TRANSITIONS, W5SM_EVENTS, W5SM_FUNCTIONS, W5SM_VARIABLES, W5SM_PARTS };
enum { W5SM_START = 1, W5SM_END = 2, W5SM_FAULT = 4 };                                  /* what a state is, added up */
enum { W5SM_FIXED, W5SM_PREVIOUS, W5SM_BY_EVENT };                                      /* where a transition goes */
enum { W5SM_ON_EVENT, W5SM_ON_VALUE, W5SM_ON_TIME, W5SM_ON_NOTHING };                   /* what sets it off. NOTHING: only its guard */
enum { W5SM_GUARD, W5SM_ACTION, W5SM_ENTER, W5SM_STAY, W5SM_EXIT };                     /* what a function is for */
enum { W5SM_IGNORE, W5SM_ERROR, W5SM_TO_FAULT };                                        /* what to do about an event that fits nothing, and about a function that failed */

/* ---- writing: a column of kind W5I_MACHINE. rows and valid stand in the W5In; the parts of all machines one after the other here. All numbers count from 0 inside each machine,
 * -1 is "none". Names are texts without nulls, different within a part of a machine */
typedef struct W5MachineIn {
    const uint64_t *ends[W5SM_PARTS];           /* part p of machine r: ends[p][r-1] .. ends[p][r]. NULL: no machine has any (states: never) */
    int unfit, failed;                          /* IGNORE, ERROR or TO_FAULT (then every machine needs a fault state) */
    const W5In *state_name; const uint8_t *state_is;                    /* exactly one START in every machine */
    const int64_t *enter, *stay, *exit;                                 /* functions, or NULL */
    const W5In *state_fields; uint32_t n_state_fields;                  /* the data of states with its starting values; null where a state does not have it */
    /* transitions, in any order. The writer sorts them by source, then priority (then as given); those from any state come last. It keeps the number each one had */
    const int64_t *source, *target;                                     /* source -1: any state. target -1: goes says where */
    const uint8_t *goes, *on;                                           /* NULL: all FIXED; all ON_EVENT */
    const int64_t *event, *guard, *action;                              /* event: with ON_EVENT, and only then */
    const W5In *value;                                                  /* with ON_VALUE, null everywhere else. valid NULL: every transition has one */
    const uint64_t *after;                                              /* nanoseconds, more than 0, with ON_TIME; else 0 */
    const uint64_t *priority; const uint8_t *reenter;                   /* lower is tried first. reenter 1: exit and enter run even when the state stays the same */
    const W5In *transition_fields; uint32_t n_transition_fields;
    const W5In *event_name; const uint8_t *internal; const W5In *payload;                   /* payload: JSON documents, {"field": "type"}, or null */
    const W5In *function_name; const uint8_t *function_for;             /* GUARD .. EXIT */
    const W5In *variable_name, *variable_start;                         /* starting values: JSON documents */
} W5MachineIn;

/* ---- reading */
typedef struct {
    uint64_t rows; uint8_t *valid; uint64_t *ends[W5SM_PARTS];          /* always all five */
    W5NodeData part[W5SM_PARTS];                                        /* key: the names. Fields of states and transitions */
    uint8_t *state_is; int64_t *enter, *stay, *exit;                    /* functions, -1: none */
    int64_t *source, *target, *event, *guard, *action;                  /* transitions, -1: none (source: any state) */
    uint64_t *out;                                                      /* per state: the end of its own transitions. Behind the last one stand those from any state */
    uint8_t *goes, *on, *reenter; uint64_t *after, *priority, *order;   /* priority and order NULL: the file has none; the order of the rows is the priority */
    int has_value, has_payload, has_start; W5Val value, payload, start;
    uint8_t *internal, *function_for;
    int unfit, failed;
} W5Machine;
/* whole machines of rows [start, start + count) of column k; every rule of SPEC 19.18 is checked */
int w5sm_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Machine *o, char *err, size_t errlen);
/* one machine of a table or of a folder of files, as it is now: from the segment or the change that holds it. Its number in *o is 0 */
int w5sm_of_row(W5Many *s, uint32_t col, uint64_t row, W5Machine *o, char *err, size_t errlen);
void w5sm_free(W5Machine *m);

/* ---- what the definition says. q: which of the machines that were read; states, transitions and functions by their numbers in it */
/* the number of a name in a part, or -1 */
int64_t w5sm_find(const W5Machine *m, uint64_t q, int part, const char *name, size_t len);
typedef struct {
    int on;                                     /* ON_EVENT: event. ON_VALUE: value, as JSON writes it ("\"paid\"", "42"). ON_TIME: waited. ON_NOTHING */
    int64_t event; const char *value; size_t value_len;
    uint64_t waited;                            /* nanoseconds in this state so far */
} W5MachineGot;
/* the first transition that fits: those of the state by priority, then those from any state. behind: -1, or the transition this gave before, when its guard said no.
 * -> its number, -1: none fits (unfit says what to do), -2: no such machine, state or transition. An end state has none */
int64_t w5sm_next(const W5Machine *m, uint64_t q, int64_t state, const W5MachineGot *got, int64_t behind);
typedef struct { int64_t state, previous; int64_t exit, action, enter, stay; } W5MachineStep;          /* the state after it; functions to call, in this order, -1: none */
/* what transition t does in this state. previous: -1 at the start; chosen: the state that the event names (BY_EVENT). -> 0, or -1 with err: there is no such state to go to */
int w5sm_go(const W5Machine *m, uint64_t q, int64_t t, int64_t state, int64_t previous, int64_t chosen, W5MachineStep *o, char *err, size_t errlen);
/* what is allowed but looks like a mistake. states[k] = 1: no way leads there from the start; transitions[k] = 1: one before it always fits first and has no guard (values are not compared).
 * Room for as many as the machine has of each. -> how many ones, -1: no such machine */
int64_t w5sm_doubts(const W5Machine *m, uint64_t q, uint8_t *states, uint8_t *transitions);

#ifdef __cplusplus
}
#endif
#endif
