/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Persistence Manager Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "persistence_manager.h"
#include "mock_pspkernel.h"

static void make_rec(JournalRecordV2 *r, u64 seq) {
    memset(r, 0, sizeof(JournalRecordV2));
    r->seq_num = seq;
    r->session_id = 1;
    r->slice_duration_s = 30;
    r->session_duration_s = (u32)(seq * 30);
    r->flags = JRNL_FLAG_NOMINAL;
}

TEST_CASE(test_persistence_success) {
    mock_vfs_reset();
    JournalEngine engine;
    journal_engine_open(&engine, "ms0:/jrn_persist.dat");

    u64 mem_seq = 0;
    JournalRecordV2 rec;
    make_rec(&rec, 1);
    PersistenceStats stats;
    memset(&stats, 0, sizeof(stats));

    ASSERT_EQ(persistence_manager_commit_record(&engine, &mem_seq, &rec, &stats), GDIARY_OK);
    ASSERT_EQ(mem_seq, 1);
    ASSERT_EQ(engine.disk_tail_seq, 1);
    ASSERT_EQ(engine.total_valid_records, 1);
    ASSERT_EQ(stats.records_written, 1);
    ASSERT_EQ(stats.bytes_written, 64);
    ASSERT_EQ(stats.write_failures, 0);
    ASSERT_EQ(stats.sync_failures, 0);

    journal_engine_close(&engine);
}

TEST_CASE(test_persistence_partial_write_golden_rule) {
    mock_vfs_reset();
    JournalEngine engine;
    journal_engine_open(&engine, "ms0:/jrn_partial.dat");

    /* First record succeeds */
    u64 mem_seq = 0;
    JournalRecordV2 r1;
    make_rec(&r1, 1);
    persistence_manager_commit_record(&engine, &mem_seq, &r1, NULL);
    ASSERT_EQ(mem_seq, 1);

    /* Second record experiences partial write (only 32 bytes written) */
    mock_set_write_limit(32);
    JournalRecordV2 r2;
    make_rec(&r2, 2);
    PersistenceStats stats;
    memset(&stats, 0, sizeof(stats));

    ASSERT_EQ(persistence_manager_commit_record(&engine, &mem_seq, &r2, &stats), GDIARY_ERR_IO);
    ASSERT_EQ(stats.write_failures, 1);

    /* GOLDEN RULE: mem_seq MUST NOT advance! */
    ASSERT_EQ(mem_seq, 1);
    ASSERT_EQ(engine.disk_tail_seq, 1);

    mock_set_write_limit(0);
    journal_engine_close(&engine);
}

TEST_CASE(test_persistence_sync_failure_golden_rule) {
    mock_vfs_reset();
    JournalEngine engine;
    journal_engine_open(&engine, "ms0:/jrn_sync_fail.dat");

    u64 mem_seq = 0;
    JournalRecordV2 r1;
    make_rec(&r1, 1);
    PersistenceStats stats;
    memset(&stats, 0, sizeof(stats));

    /* Inject sync failure */
    mock_set_fail_sync(1);

    ASSERT_EQ(persistence_manager_commit_record(&engine, &mem_seq, &r1, &stats), GDIARY_ERR_IO);
    ASSERT_EQ(stats.sync_failures, 1);

    /* GOLDEN RULE: mem_seq MUST NOT advance without confirmed sync! */
    ASSERT_EQ(mem_seq, 0);
    ASSERT_EQ(engine.disk_tail_seq, 0);

    journal_engine_close(&engine);
}

TEST_CASE(test_persistence_errors_and_null) {
    mock_vfs_reset();
    JournalEngine engine;
    journal_engine_open(&engine, "ms0:/jrn_err.dat");
    u64 mem_seq = 0;
    JournalRecordV2 r;
    make_rec(&r, 1);

    ASSERT_EQ(persistence_manager_commit_record(NULL, &mem_seq, &r, NULL), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(persistence_manager_commit_record(&engine, NULL, &r, NULL), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(persistence_manager_commit_record(&engine, &mem_seq, NULL, NULL), GDIARY_ERR_INVALID_ARG);

    /* Closed engine */
    journal_engine_close(&engine);
    ASSERT_EQ(persistence_manager_commit_record(&engine, &mem_seq, &r, NULL), GDIARY_ERR_IO);
}

void run_persistence_tests(void) {
    RUN_TEST(test_persistence_success);
    RUN_TEST(test_persistence_partial_write_golden_rule);
    RUN_TEST(test_persistence_sync_failure_golden_rule);
    RUN_TEST(test_persistence_errors_and_null);
}
