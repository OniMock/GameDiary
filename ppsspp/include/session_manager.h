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
    u32 run_nonce;
    char counter_path[160];
    int is_degraded;
} SessionContext;

/* Initialization: reads/increments session_counter.dat and sets up run identity */
int  session_manager_init(SessionContext *ctx, const char *counter_path);

/* Check if in-memory run identity was reverted by Save State from an earlier execution */
int  session_manager_check_inter_session_rollback(const SessionContext *ctx, u64 mem_session_id);

/* Inspect if run was restored from a different emulator boot instance */
int  session_manager_is_restored_from_different_run(const SessionContext *ctx);

/* Reconcile context if restored from a different emulator boot (allocates fresh session_id).
 * Returns 1 if reconciled, 0 if same run, or negative error code. */
int  session_manager_reconcile_restored_run(SessionContext *ctx);

/* Allocate a fresh monotonic session_id for a new game/session in the same boot,
 * preserving run_nonce and host_instance_id. */
int  session_manager_next_session(SessionContext *ctx);

/* Recover corrupted session counter by setting next value based on highest seen session_id */
int  session_manager_recover_counter(const char *counter_path, u64 highest_seen_id);

/* Testing helper to simulate RAM reversion from a Save State */
void session_manager_simulate_save_state_restore(u64 restored_boot_run_id);

/* B6: Intra-boot runtime progression marker (independent of persisted DB contracts) */
#define RUNTIME_MARKER_MAGIC   0x524D5447U /* 'GTMR' */
#define RUNTIME_MARKER_VERSION 1U
#define RUNTIME_MARKER_SIZE    36U

typedef struct {
    u32 magic;
    u32 version;
    u32 run_nonce;
    u32 reserved;
    u64 runtime_tick_seq;
    u64 session_id;
    u32 crc32;
} RuntimeMarker;

void runtime_marker_pack(const RuntimeMarker *src, u8 *out_36);
int  runtime_marker_unpack(const u8 *in_36, size_t len, RuntimeMarker *dst);
int  runtime_marker_read(const char *db_dir, RuntimeMarker *out_marker);
int  runtime_marker_write(const char *db_dir, const RuntimeMarker *marker);

#ifdef __cplusplus
}
#endif

#endif /* _SESSION_MANAGER_H_ */
