/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Journal Engine Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "journal_engine.h"
#include "mock_pspkernel.h"

static void make_test_record(JournalRecordV2 *rec, u64 seq) {
    memset(rec, 0, sizeof(JournalRecordV2));
    rec->seq_num = seq;
    rec->session_id = 1;
    rec->slice_duration_s = 30;
    rec->session_duration_s = (u32)(seq * 30);
    rec->flags = JRNL_FLAG_NOMINAL;
    rec->wall_year = 2026;
    rec->wall_month = 11;
    rec->wall_day = 18;
    rec->wall_status = 0x01;
}

TEST_CASE(test_journal_engine_basic_lifecycle) {
    mock_vfs_reset();
    const char *jpath = "ms0:/PSP/COMMON/GameDiary/journals/jrn_test.dat";

    JournalEngine engine;
    ASSERT_EQ(journal_engine_open(&engine, jpath), GDIARY_OK);
    ASSERT_EQ(engine.is_open, 1);
    ASSERT_EQ(engine.disk_tail_seq, 0);
    ASSERT_EQ(engine.total_valid_records, 0);

    /* Append 3 records */
    for (u64 s = 1; s <= 3; s++) {
        JournalRecordV2 rec;
        make_test_record(&rec, s);
        ASSERT_EQ(journal_engine_append(&engine, &rec), GDIARY_OK);
        ASSERT_EQ(engine.disk_tail_seq, s);
        ASSERT_EQ(engine.total_valid_records, s);
    }

    /* Read back records */
    for (u64 s = 0; s < 3; s++) {
        JournalRecordV2 r;
        ASSERT_EQ(journal_engine_read_at(&engine, s, &r), GDIARY_OK);
        ASSERT_EQ(r.seq_num, s + 1);
    }

    /* Read out of bounds */
    JournalRecordV2 out;
    ASSERT_EQ(journal_engine_read_at(&engine, 99, &out), GDIARY_ERR_IO);

    journal_engine_close(&engine);
    ASSERT_EQ(engine.is_open, 0);

    /* Re-open: verifies tail recovery */
    JournalEngine reopen;
    ASSERT_EQ(journal_engine_open(&reopen, jpath), GDIARY_OK);
    ASSERT_EQ(reopen.disk_tail_seq, 3);
    ASSERT_EQ(reopen.total_valid_records, 3);
    journal_engine_close(&reopen);
}

TEST_CASE(test_journal_engine_torn_write_and_corruption_recovery) {
    mock_vfs_reset();
    const char *jpath = "ms0:/jrn_torn.dat";

    JournalEngine engine;
    journal_engine_open(&engine, jpath);

    /* Write 2 valid records */
    JournalRecordV2 r1, r2;
    make_test_record(&r1, 1);
    make_test_record(&r2, 2);
    journal_engine_append(&engine, &r1);
    journal_engine_append(&engine, &r2);
    journal_engine_close(&engine);

    ASSERT_EQ(mock_vfs_get_file_size(jpath), 128);

    /* Append 20 bytes of trailing torn-write garbage directly to VFS */
    u8 garbage[20];
    memset(garbage, 0xEE, sizeof(garbage));
    SceUID fd = sceIoOpen(jpath, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(fd, garbage, sizeof(garbage));
    sceIoClose(fd);

    ASSERT_EQ(mock_vfs_get_file_size(jpath), 148);

    /* Open journal: scan and recover tail must truncate file physically back to 128 bytes */
    JournalEngine recover_eng;
    ASSERT_EQ(journal_engine_open(&recover_eng, jpath), GDIARY_OK);
    ASSERT_EQ(recover_eng.total_valid_records, 2);
    ASSERT_EQ(recover_eng.disk_tail_seq, 2);
    journal_engine_close(&recover_eng);

    ASSERT_EQ(mock_vfs_get_file_size(jpath), 128);

    /* Append 64 bytes of corrupt record (r == 64, but unpack fails) */
    u8 bad_rec[64];
    memset(bad_rec, 0xAA, sizeof(bad_rec));
    fd = sceIoOpen(jpath, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(fd, bad_rec, sizeof(bad_rec));
    sceIoClose(fd);

    ASSERT_EQ(journal_engine_open(&recover_eng, jpath), GDIARY_OK);
    ASSERT_EQ(recover_eng.total_valid_records, 2);
    journal_engine_close(&recover_eng);
}

TEST_CASE(test_journal_engine_error_paths) {
    mock_vfs_reset();
    JournalEngine engine;

    ASSERT_EQ(journal_engine_open(NULL, "path"), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(journal_engine_open(&engine, NULL), GDIARY_ERR_INVALID_ARG);

    /* Open failure */
    mock_set_fail_open(1);
    ASSERT_EQ(journal_engine_open(&engine, "path"), GDIARY_ERR_IO);

    /* Append with write failure */
    journal_engine_open(&engine, "ms0:/err.dat");
    JournalRecordV2 r;
    make_test_record(&r, 1);
    mock_set_fail_write(1);
    ASSERT_EQ(journal_engine_append(&engine, &r), GDIARY_ERR_IO);

    /* Append with sync failure */
    mock_set_fail_sync(1);
    ASSERT_EQ(journal_engine_append(&engine, &r), GDIARY_ERR_IO);

    /* Truncate to size equal to current size */
    ASSERT_EQ(journal_engine_truncate_to_record_count(&engine, 1), GDIARY_OK);

    /* Append another record so file has 2 records (128 bytes) */
    make_test_record(&r, 2);
    ASSERT_EQ(journal_engine_append(&engine, &r), GDIARY_OK);

    /* Truncate with src open failure */
    mock_set_fail_open(1);
    ASSERT_EQ(journal_engine_truncate_to_record_count(&engine, 1), GDIARY_ERR_IO);

    /* Reopen engine fd since previous failure closed it */
    engine.fd = sceIoOpen(engine.journal_path, PSP_O_RDWR, 0777);
    ASSERT_TRUE(engine.fd >= 0);

    /* Truncate with tmp open failure */
    mock_set_fail_open_skip(1, 1);
    ASSERT_EQ(journal_engine_truncate_to_record_count(&engine, 1), GDIARY_ERR_IO);

    /* Truncate with write error during copy (copied != target_size branch) */
    mock_set_fail_write(1);
    ASSERT_EQ(journal_engine_truncate_to_record_count(&engine, 1), GDIARY_OK);

    journal_engine_close(&engine);

    /* Reopen and lseek failure inside journal_engine_scan_and_recover_tail */
    const char *reopen_j = "ms0:/reopen_err.dat";
    ASSERT_EQ(journal_engine_open(&engine, reopen_j), GDIARY_OK);
    mock_set_fail_lseek(2);
    ASSERT_EQ(journal_engine_scan_and_recover_tail(&engine), GDIARY_ERR_IO);
    mock_set_fail_open_skip(0, 1);
    mock_set_fail_lseek(1);
    ASSERT_EQ(journal_engine_scan_and_recover_tail(&engine), GDIARY_ERR_IO);
    journal_engine_close(&engine);

    /* Scan when fd < 0 and reopen fails (L95-96) */
    engine.is_open = 1;
    engine.fd = -1;
    mock_set_fail_open(1);
    ASSERT_EQ(journal_engine_scan_and_recover_tail(&engine), GDIARY_ERR_IO);
    engine.is_open = 0;
}

void run_journal_engine_tests(void) {
    RUN_TEST(test_journal_engine_basic_lifecycle);
    RUN_TEST(test_journal_engine_torn_write_and_corruption_recovery);
    RUN_TEST(test_journal_engine_error_paths);
}
