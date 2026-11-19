/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Recovery Manager Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "recovery_manager.h"
#include "journal_consolidator.h"
#include "journal_engine.h"
#include "mock_pspkernel.h"

TEST_CASE(test_recovery_clean_init) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    RecoveryResult res;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_CLEAN_INIT);
    ASSERT_EQ(res.generation_id, 1);

    char gpath[256], spath[256], mpath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    snprintf(mpath, sizeof(mpath), "%s/consolidation.manifest", db);

    ASSERT_TRUE(mock_vfs_file_exists(gpath));
    ASSERT_TRUE(mock_vfs_file_exists(spath));
    ASSERT_TRUE(mock_vfs_file_exists(mpath));
}

TEST_CASE(test_recovery_stable_gen_and_regen_manifest) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Create clean base first */
    RecoveryResult res1;
    recovery_manager_check_and_recover(db, jr, &res1);

    char mpath[256];
    snprintf(mpath, sizeof(mpath), "%s/consolidation.manifest", db);

    /* Delete manifest to test REC-09 manifest regeneration */
    mock_vfs_reset(); /* clear VFS, then initialize and remove manifest */
    recovery_manager_check_and_recover(db, jr, &res1);
    ASSERT_TRUE(mock_vfs_file_exists(mpath));

    sceIoRemove(mpath);
    ASSERT_FALSE(mock_vfs_file_exists(mpath));

    /* Recovery must detect stable gen and regenerate manifest */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(res2.generation_id, 1);
    ASSERT_TRUE(mock_vfs_file_exists(mpath));

    /* Run again with valid manifest already matching generation */
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_STABLE_GEN);

    /* Test legitimate PSP additions update in games.dat header */
    char spath[256];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    u8 raw_entry[12];
    put_le32(&raw_entry[0], 100);
    put_le32(&raw_entry[4], 300);
    put_le32(&raw_entry[8], 1700000000);
    mock_vfs_write_file(spath, raw_entry, 12);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_STABLE_GEN);
}

TEST_CASE(test_recovery_roll_forward_restore_intent) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Stage games.restoring and sessions.restoring */
    char grestore[256], srestore[256], rintent_path[256];
    snprintf(grestore, sizeof(grestore), "%s/games.restoring", db);
    snprintf(srestore, sizeof(srestore), "%s/sessions.restoring", db);
    snprintf(rintent_path, sizeof(rintent_path), "%s/restore.intent", db);

    mock_vfs_write_file(grestore, "games_restored_content", 22);
    mock_vfs_write_file(srestore, "", 0);

    /* Write COMMITTED restore.intent */
    RestoreIntent rintent;
    memset(&rintent, 0, sizeof(rintent));
    rintent.intent_magic = RESTORE_INTENT_MAGIC;
    rintent.format_version = 1;
    rintent.intent_size = RESTORE_INTENT_SIZE;
    rintent.target_gen_id = 9;
    rintent.transaction_state = TX_STATE_COMMITTED;

    u8 raw[64];
    restore_intent_pack(&rintent, raw);
    mock_vfs_write_file(rintent_path, raw, 64);

    RecoveryResult res;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_ROLL_FORWARD);
    ASSERT_EQ(res.generation_id, 9);

    /* Destination files must exist now */
    char gpath[256], spath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    ASSERT_TRUE(mock_vfs_file_exists(gpath));
    ASSERT_TRUE(mock_vfs_file_exists(spath));
    ASSERT_FALSE(mock_vfs_file_exists(rintent_path));

    /* Aborted restore intent (TX_STATE_PREPARED) */
    mock_vfs_write_file(grestore, "games_restored_content", 22);
    rintent.transaction_state = TX_STATE_PREPARED;
    restore_intent_pack(&rintent, raw);
    mock_vfs_write_file(rintent_path, raw, 64);
    /* Corrupt games.dat so it considers database inconsistent and reads restore.intent */
    mock_vfs_write_file(gpath, "corrupt", 7);
    recovery_manager_check_and_recover(db, jr, &res);
    ASSERT_FALSE(mock_vfs_file_exists(grestore));
    ASSERT_FALSE(mock_vfs_file_exists(rintent_path));

    /* Corrupted restore intent (invalid magic/CRC) */
    mock_vfs_write_file(gpath, "corrupt", 7);
    mock_vfs_write_file(rintent_path, "corrupt_intent_bytes_64_bytes_0123456789012345678901234567890123456", 64);
    recovery_manager_check_and_recover(db, jr, &res);
    ASSERT_FALSE(mock_vfs_file_exists(rintent_path));
}

TEST_CASE(test_recovery_tier2_backup_restore) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* First run consolidation to create database and backup */
    ConsolidatorContext cctx;
    journal_consolidator_init(&cctx, db, jr);
    journal_consolidator_run(&cctx); /* Gen 1 */
    journal_consolidator_run(&cctx); /* Gen 2, creates backup gen 1 */

    /* Corrupt games.dat to trigger inconsistency */
    char gpath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    mock_vfs_write_file(gpath, "corrupt_games_dat", 17);

    RecoveryResult res;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);
    ASSERT_EQ(res.generation_id, 1);

    /* Test copy failure paths during Tier 2 */
    mock_vfs_write_file(gpath, "corrupt", 7);
    mock_set_fail_open_skip(7, 1);
    recovery_manager_check_and_recover(db, jr, &res);

    mock_vfs_write_file(gpath, "corrupt", 7);
    mock_set_fail_write_skip(1, 1);
    recovery_manager_check_and_recover(db, jr, &res);

    mock_vfs_write_file(gpath, "corrupt", 7);
    mock_set_fail_malloc(1);
    recovery_manager_check_and_recover(db, jr, &res);
}

TEST_CASE(test_recovery_tier3_rebuild_from_journals) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Create sample journal */
    char jpath[256];
    snprintf(jpath, sizeof(jpath), "%s/jrn_555.dat", jr);
    JournalEngine jeng;
    journal_engine_open(&jeng, jpath);
    JournalRecordV2 rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq_num = 1;
    rec.session_id = 1;
    rec.slice_duration_s = 30;
    rec.wall_year = 2026;
    rec.wall_day = 18;
    journal_engine_append(&jeng, &rec);
    journal_engine_close(&jeng);

    /* Run recovery without any database or backups present */
    RecoveryResult res;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER3_REBUILD);
    ASSERT_EQ(res.generation_id, 2); /* 1 + 1 from consolidation */
    ASSERT_EQ(res.games_count, 1);
    ASSERT_EQ(res.sessions_count, 1);
}

TEST_CASE(test_recovery_null_args) {
    ASSERT_EQ(recovery_manager_check_and_recover(NULL, NULL, NULL), GDIARY_ERR_INVALID_ARG);
}

void run_recovery_manager_tests(void) {
    RUN_TEST(test_recovery_clean_init);
    RUN_TEST(test_recovery_stable_gen_and_regen_manifest);
    RUN_TEST(test_recovery_roll_forward_restore_intent);
    RUN_TEST(test_recovery_tier2_backup_restore);
    RUN_TEST(test_recovery_tier3_rebuild_from_journals);
    RUN_TEST(test_recovery_null_args);
}
