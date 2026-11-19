#ifndef _SESSION_MANAGER_H_
#define _SESSION_MANAGER_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Session & Run Identity Manager
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "journal_serialization.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    u64 session_id;
    u64 boot_run_id;
    u64 host_instance_id;
    int is_degraded;
} SessionContext;

/* Initialization: reads/increments session_counter.dat and sets up run identity */
int  session_manager_init(SessionContext *ctx, const char *counter_path);

/* Check if in-memory run identity was reverted by Save State from an earlier execution */
int  session_manager_check_inter_session_rollback(const SessionContext *ctx, u64 mem_session_id);

/* Inspect if run was restored from a different emulator boot instance */
int  session_manager_is_restored_from_different_run(const SessionContext *ctx);

/* Recover corrupted session counter by setting next value based on highest seen session_id */
int  session_manager_recover_counter(const char *counter_path, u64 highest_seen_id);

/* Testing helper to simulate RAM reversion from a Save State */
void session_manager_simulate_save_state_restore(u64 restored_boot_run_id);

#ifdef __cplusplus
}
#endif

#endif /* _SESSION_MANAGER_H_ */
