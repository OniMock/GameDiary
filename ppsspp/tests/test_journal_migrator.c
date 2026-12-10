/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Journal Migrator Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "journal_migrator.h"
#include "journal_engine.h"
#include "mock_pspkernel.h"

#define LEGACY_MAGIC 0x4A524E4CU

typedef struct {
    u32 magic;
    u32 session_id;
    u32 seq_num;
    u32 game_uid;
    u32 slice_duration;
    u32 timestamp;
    u32 flags;
    u32 checksum;
} __attribute__((packed, aligned(4))) RawV1Rec;

static void write_v1_record(u8 *buf, u32 session, u32 seq, u32 uid, u32 duration, u32 ts) {
    RawV1Rec r;
    r.magic = LEGACY_MAGIC;
    r.session_id = session;
    r.seq_num = seq;
    r.game_uid = uid;
    r.slice_duration = duration;
    r.timestamp = ts;
    r.flags = 1;
    r.checksum = journal_calc_crc32(&r, 28);
    memcpy(buf, &r, 32);
}

TEST_CASE(test_migrator_check_needed) {
    mock_vfs_reset();
    const char *legacy = "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_live_journal.dat";
    const char *rcpt = "ms0:/migration.receipt";

    /* No legacy file */
    ASSERT_EQ(journal_migrator_check_needed(legacy, rcpt), 0);
    ASSERT_EQ(journal_migrator_check_needed(NULL, rcpt), 0);

    /* Write 1 valid legacy record */
    u8 raw_v1[32];
    write_v1_record(raw_v1, 10, 1, 9999, 30, 1700000000U);
    mock_vfs_write_file(legacy, raw_v1, 32);

    /* Now migration is needed */
    ASSERT_EQ(journal_migrator_check_needed(legacy, rcpt), 1);

    /* Write COMMITTED receipt */
    MigrationReceipt receipt;
    memset(&receipt, 0, sizeof(receipt));
    receipt.receipt_magic = MIGRATION_RECEIPT_MAGIC;
    receipt.format_version = 1;
    receipt.receipt_size = MIGRATION_RECEIPT_SIZE;
    receipt.migration_state = TX_STATE_COMMITTED;
    u8 raw_rcpt[64];
    migration_receipt_pack(&receipt, raw_rcpt);
    mock_vfs_write_file(rcpt, raw_rcpt, 64);

    /* Once receipt is COMMITTED, migration is no longer needed */
    ASSERT_EQ(journal_migrator_check_needed(legacy, rcpt), 0);
}

TEST_CASE(test_migrator_run_success) {
    mock_vfs_reset();
    const char *legacy = "ms0:/poc_live.dat";
    const char *jr = "ms0:/journals";
    const char *rcpt = "ms0:/migration.receipt";

    /* Write 2 records for game 777 */
    u8 raw_v1[64];
    write_v1_record(&raw_v1[0], 1, 1, 777, 30, 1700000000U);
    write_v1_record(&raw_v1[32], 1, 2, 777, 30, 1700000030U);
    mock_vfs_write_file(legacy, raw_v1, 64);

    MigrationReceipt out_rcpt;
    ASSERT_EQ(journal_migrator_run(legacy, jr, rcpt, &out_rcpt), GDIARY_OK);
    ASSERT_EQ(out_rcpt.target_v2_records, 2);
    ASSERT_EQ(out_rcpt.migration_state, TX_STATE_COMMITTED);

    /* Target journal must exist */
    char target_jrn[256];
    snprintf(target_jrn, sizeof(target_jrn), "%s/jrn_777.dat", jr);
    ASSERT_TRUE(mock_vfs_file_exists(target_jrn));

    /* Verify emu_time_us is properly mapped from legacy timestamp */
    u8 raw64[64];
    size_t sz = 0;
    mock_vfs_read_file(target_jrn, raw64, 64, &sz);
    JournalRecordV2 v2;
    ASSERT_EQ(journal_record_v2_unpack(raw64, &v2), GDIARY_OK);
    ASSERT_EQ(v2.emu_time_us, (u64)1700000000ULL * 1000000ULL);

    /* Legacy file renamed to .migrated */
    char migrated_name[256];
    snprintf(migrated_name, sizeof(migrated_name), "%s.migrated", legacy);
    ASSERT_TRUE(mock_vfs_file_exists(migrated_name));
    ASSERT_FALSE(mock_vfs_file_exists(legacy));
}

TEST_CASE(test_migrator_error_cases) {
    mock_vfs_reset();
    MigrationReceipt r;

    ASSERT_EQ(journal_migrator_run(NULL, "jr", "rcpt", &r), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(journal_migrator_run("leg", NULL, "rcpt", &r), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(journal_migrator_run("leg", "jr", NULL, &r), GDIARY_ERR_INVALID_ARG);

    /* Legacy file not found */
    ASSERT_EQ(journal_migrator_run("ms0:/missing.dat", "jr", "rcpt", &r), GDIARY_ERR_NOT_FOUND);

    /* Legacy file too short (< 32B) */
    mock_vfs_write_file("ms0:/short.dat", "short", 5);
    ASSERT_EQ(journal_migrator_run("ms0:/short.dat", "jr", "rcpt", &r), GDIARY_ERR_INVALID_ARG);

    /* Legacy file read failure */
    mock_vfs_write_file("ms0:/read_fail.dat", "01234567890123456789012345678901", 32);
    mock_set_fail_read(1);
    ASSERT_EQ(journal_migrator_run("ms0:/read_fail.dat", "jr", "rcpt", &r), GDIARY_ERR_IO);
}

TEST_CASE(test_migrator_tail_crc_and_tail_read_error) {
    mock_vfs_reset();
    const char *legacy = "ms0:/legacy_tail.dat";
    const char *jr = "ms0:/jr_tail";
    const char *rcpt = "ms0:/rcpt_tail.dat";

    /* 1 valid 32B record + 17B trailing partial bytes => total_read < file_size */
    u8 buf[49];
    memset(buf, 0x5A, sizeof(buf));
    write_v1_record(buf, 1, 1, 555, 10, 1700000100U);
    mock_vfs_write_file(legacy, buf, sizeof(buf));

    MigrationReceipt out_rcpt;
    ASSERT_EQ(journal_migrator_run(legacy, jr, rcpt, &out_rcpt), GDIARY_OK);
    ASSERT_EQ(out_rcpt.target_v2_records, 1);

    /* Fail lseek during tail CRC scan (skip initial lseek(SEEK_END), fail if needed) or test corrupt tail */
    mock_vfs_reset();
    mock_vfs_write_file(legacy, buf, sizeof(buf));
    mock_set_fail_read(1);
    ASSERT_EQ(journal_migrator_run(legacy, jr, rcpt, &out_rcpt), GDIARY_ERR_IO);
}

void run_journal_migrator_tests(void) {
    RUN_TEST(test_migrator_check_needed);
    RUN_TEST(test_migrator_run_success);
    RUN_TEST(test_migrator_error_cases);
    RUN_TEST(test_migrator_tail_crc_and_tail_read_error);
}
