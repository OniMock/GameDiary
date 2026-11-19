/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Rollback Reconciler Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "rollback_reconciler.h"
#include "mock_pspkernel.h"

static void append_dummy_rec(JournalEngine *eng, u64 seq) {
    JournalRecordV2 r;
    memset(&r, 0, sizeof(r));
    r.seq_num = seq;
    r.session_id = 1;
    r.slice_duration_s = 30;
    r.flags = JRNL_FLAG_NOMINAL;
    journal_engine_append(eng, &r);
}

TEST_CASE(test_reconciler_scenario_a_rollback) {
    mock_vfs_reset();
    JournalEngine engine;
    journal_engine_open(&engine, "ms0:/jrn_scen_a.dat");

    /* Create 5 records physically */
    for (u64 i = 1; i <= 5; i++) {
        append_dummy_rec(&engine, i);
    }
    ASSERT_EQ(engine.disk_tail_seq, 5);

    /* Session init */
    SessionContext sctx;
    session_manager_init(&sctx, "ms0:/sess_a.dat");

    /* Memory reverted to seq 2 (Load State) */
    u64 mem_seq = 2;
    u64 last_emu = 2000000;

    ReconciliationPlan plan;
    ASSERT_EQ(rollback_reconciler_evaluate(&mem_seq, &engine, &sctx, 3000000, &last_emu, &plan), GDIARY_OK);

    ASSERT_EQ(plan.scenario, SCENARIO_A_ROLLBACK_DETECTED);
    ASSERT_EQ(plan.target_seq, 6); /* disk_tail_seq + 1 */
    ASSERT_EQ(plan.restored_from_seq, 2); /* restored from memory seq */
    ASSERT_EQ(plan.reconciliation_flags, JRNL_FLAG_ROLLBACK_RECONCILED);
    ASSERT_EQ(plan.is_reconciled, 1);

    /* Inter-session rollback test */
    session_manager_simulate_save_state_restore(0x11223344ULL);
    ASSERT_EQ(rollback_reconciler_evaluate(&mem_seq, &engine, &sctx, 3000000, &last_emu, &plan), GDIARY_OK);
    ASSERT_EQ(plan.reconciliation_flags, JRNL_FLAG_INTER_SESSION_REC);
    session_manager_simulate_save_state_restore(sctx.host_instance_id);

    journal_engine_close(&engine);
}

TEST_CASE(test_reconciler_scenario_b_nominal_and_soft_reset) {
    mock_vfs_reset();
    JournalEngine engine;
    journal_engine_open(&engine, "ms0:/jrn_scen_b.dat");

    for (u64 i = 1; i <= 5; i++) {
        append_dummy_rec(&engine, i);
    }

    SessionContext sctx;
    session_manager_init(&sctx, "ms0:/sess_b.dat");

    u64 mem_seq = 5;
    u64 last_emu = 5000000;

    ReconciliationPlan plan;
    /* Nominal advance: emu time advances */
    ASSERT_EQ(rollback_reconciler_evaluate(&mem_seq, &engine, &sctx, 6000000, &last_emu, &plan), GDIARY_OK);
    ASSERT_EQ(plan.scenario, SCENARIO_B_NOMINAL_FLOW);
    ASSERT_EQ(plan.target_seq, 6);
    ASSERT_EQ(plan.restored_from_seq, 0);
    ASSERT_EQ(plan.reconciliation_flags, JRNL_FLAG_NOMINAL);
    ASSERT_EQ(last_emu, 6000000);

    /* Soft-reset check: emu time regresses while mem_seq == disk_tail_seq */
    ASSERT_EQ(rollback_reconciler_evaluate(&mem_seq, &engine, &sctx, 1000000, &last_emu, &plan), GDIARY_OK);
    ASSERT_EQ(plan.scenario, SCENARIO_B_NOMINAL_FLOW);
    ASSERT_EQ(last_emu, 1000000); /* reanchored */

    journal_engine_close(&engine);
}

TEST_CASE(test_reconciler_scenario_c_ram_ahead) {
    mock_vfs_reset();
    JournalEngine engine;
    journal_engine_open(&engine, "ms0:/jrn_scen_c.dat");

    /* Disk has 3 records physically */
    for (u64 i = 1; i <= 3; i++) {
        append_dummy_rec(&engine, i);
    }
    ASSERT_EQ(engine.disk_tail_seq, 3);

    SessionContext sctx;
    session_manager_init(&sctx, "ms0:/sess_c.dat");

    /* RAM claims 7 */
    u64 mem_seq = 7;
    u64 last_emu = 3000000;

    ReconciliationPlan plan;
    ASSERT_EQ(rollback_reconciler_evaluate(&mem_seq, &engine, &sctx, 4000000, &last_emu, &plan), GDIARY_OK);

    ASSERT_EQ(plan.scenario, SCENARIO_C_RAM_AHEAD_OF_DISK);
    /* In-memory sequence was forced to realign to disk_tail_seq (3) */
    ASSERT_EQ(mem_seq, 3);
    ASSERT_EQ(plan.target_seq, 4); /* disk_tail_seq + 1 */
    ASSERT_EQ(plan.reconciliation_flags, JRNL_FLAG_SEQUENCE_REALIGNED);
    ASSERT_EQ(plan.is_reconciled, 1);

    journal_engine_close(&engine);
}

TEST_CASE(test_reconciler_null_args) {
    u64 mem = 1;
    JournalEngine engine;
    memset(&engine, 0, sizeof(engine));
    ReconciliationPlan plan;
    SessionContext sctx;
    memset(&sctx, 0, sizeof(sctx));
    u64 last = 0;

    ASSERT_EQ(rollback_reconciler_evaluate(NULL, &engine, &sctx, 0, &last, &plan), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(rollback_reconciler_evaluate(&mem, NULL, &sctx, 0, &last, &plan), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(rollback_reconciler_evaluate(&mem, &engine, &sctx, 0, &last, NULL), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(rollback_reconciler_evaluate(&mem, &engine, &sctx, 0, NULL, &plan), GDIARY_ERR_INVALID_ARG);
}

void run_rollback_reconciler_tests(void) {
    RUN_TEST(test_reconciler_scenario_a_rollback);
    RUN_TEST(test_reconciler_scenario_b_nominal_and_soft_reset);
    RUN_TEST(test_reconciler_scenario_c_ram_ahead);
    RUN_TEST(test_reconciler_null_args);
}
