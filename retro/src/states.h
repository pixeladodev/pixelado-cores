/* Party's save states in the retro frontend (PA-GAME-029, 2026-12-27-states-contract.md): slots 1..8 in
 * PIXELADO_STATES_DIR, written whole as .tmp files and renamed (.pic, .srm, .state last), with an undo set
 * written before every load. The state holds no save RAM on GBA: the game's .srm travels beside it and, after
 * a load, the game's own save file is rewritten whole from it, atomically. Without the directory nothing here
 * runs and nothing changes. */
#ifndef PX_STATES_H
#define PX_STATES_H

#include <stddef.h>
#include <stdint.h>

enum px_states_why {
    PX_STATES_OK = 0,
    PX_STATES_ONLINE,
    PX_STATES_VERSION,
    PX_STATES_MISSING,
    PX_STATES_IO,
    PX_STATES_SPACE,
    PX_STATES_UNSUPPORTED
};
const char *px_states_why_name(int why);   /* the contract's words ("online", "space", ...); OK: "ok" */

/* the reported statever: gpSP's GBA_STATE_VERSION (its savestate.h) mixed with our own constant, so it
 * changes exactly when an older gpSP state stops loading (bump the mix if gpSP's version moves) */
uint32_t px_states_version(void);

/* test-only fault injection, as in the DS core's states_store (NULL in the frontend) */
typedef struct px_states_fault {
    long long cut_after;   /* stop a write after this many bytes (-1: no cut) */
    int no_space;          /* fail as a full card */
} px_states_fault;

/* 1: PIXELADO_STATES_DIR is set (Party's states exist; the core's own are off where the frontend has any) */
int px_states_on(void);

/* save/load slot 1..8 through the core, at the caller's paused moment: a refusal changes nothing */
int px_states_save(int slot, const px_states_fault *fault);
int px_states_load(int slot, const px_states_fault *fault);

#endif
