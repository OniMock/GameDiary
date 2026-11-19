#ifndef _ROLLBACK_RECONCILER_H_
#define _ROLLBACK_RECONCILER_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Rollback Detection & Reconciliation Engine
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "journal_serialization.h"
#include "journal_engine.h"
#include "session_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SCENARIO_A_ROLLBACK_DETECTED = 1,  /* mem_seq < disk_tail_seq */
    SCENARIO_B_NOMINAL_FLOW,           /* mem_seq == disk_tail_seq */
    SCENARIO_C_RAM_AHEAD_OF_DISK       /* mem_seq > disk_tail_seq */
} RollbackScenario;

typedef struct {
    RollbackScenario scenario;
    u64 target_seq;
    u64 restored_from_seq;
    u32 reconciliation_flags;
    int is_reconciled;
} ReconciliationPlan;

/* Evaluates memory state vs disk tail and generates reconciliation plan */
int  rollback_reconciler_evaluate(u64 *in_out_mem_seq,
                                  JournalEngine *engine,
                                  const SessionContext *session_ctx,
                                  u64 cur_emu_time,
                                  u64 *in_out_last_seen_emu,
                                  ReconciliationPlan *plan);

#ifdef __cplusplus
}
#endif

#endif /* _ROLLBACK_RECONCILER_H_ */
