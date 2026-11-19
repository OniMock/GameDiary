/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Rollback Detection & Reconciliation Engine Implementation
 * -------------------------------------------------------------
 */

#include "rollback_reconciler.h"
#include <string.h>

int rollback_reconciler_evaluate(u64 *in_out_mem_seq,
                                  JournalEngine *engine,
                                  const SessionContext *session_ctx,
                                  u64 cur_emu_time,
                                  u64 *in_out_last_seen_emu,
                                  ReconciliationPlan *plan) {
    if (!in_out_mem_seq || !engine || !plan || !in_out_last_seen_emu) {
        return GDIARY_ERR_INVALID_ARG;
    }

    memset(plan, 0, sizeof(ReconciliationPlan));

    /* Rescan physical disk tail to guarantee physical reality vs RAM */
    journal_engine_scan_and_recover_tail(engine);

    u64 mem_seq = *in_out_mem_seq;
    u64 disk_tail = engine->disk_tail_seq;

    /* Scenario A: Memory is behind disk tail (Load State Rollback) */
    if (mem_seq < disk_tail) {
        plan->scenario = SCENARIO_A_ROLLBACK_DETECTED;
        plan->target_seq = disk_tail + 1;
        plan->restored_from_seq = mem_seq;
        plan->reconciliation_flags = JRNL_FLAG_ROLLBACK_RECONCILED;

        if (session_ctx && session_manager_is_restored_from_different_run(session_ctx)) {
            plan->reconciliation_flags = JRNL_FLAG_INTER_SESSION_REC;
        }

        plan->is_reconciled = 1;
        *in_out_last_seen_emu = cur_emu_time;
        return GDIARY_OK;
    }

    /* Scenario B: Memory matches disk tail exactly (Nominal Flow) */
    if (mem_seq == disk_tail) {
        plan->scenario = SCENARIO_B_NOMINAL_FLOW;
        plan->target_seq = mem_seq + 1;
        plan->restored_from_seq = 0;
        plan->reconciliation_flags = JRNL_FLAG_NOMINAL;
        plan->is_reconciled = 0;

        /* Engine Soft-Reset Check: emu_time regressed while sequence stayed intact */
        if (cur_emu_time < *in_out_last_seen_emu) {
            /* Reanchor baseline without setting rollback reconciliation flags */
            *in_out_last_seen_emu = cur_emu_time;
        } else {
            *in_out_last_seen_emu = cur_emu_time;
        }
        return GDIARY_OK;
    }

    /* Scenario C: Memory is ahead of disk tail (Unflushed write / external truncation) */
    /* Rescan disk tail to guarantee physical reality */
    journal_engine_scan_and_recover_tail(engine);
    disk_tail = engine->disk_tail_seq;

    /* Force RAM realignment to disk tail */
    *in_out_mem_seq = disk_tail;

    plan->scenario = SCENARIO_C_RAM_AHEAD_OF_DISK;
    plan->target_seq = disk_tail + 1;
    plan->restored_from_seq = disk_tail;
    plan->reconciliation_flags = JRNL_FLAG_SEQUENCE_REALIGNED;
    plan->is_reconciled = 1;

    *in_out_last_seen_emu = cur_emu_time;
    return GDIARY_OK;
}
