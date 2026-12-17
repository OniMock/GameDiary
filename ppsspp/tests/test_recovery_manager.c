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
#include "common/db_schema.h"
#include <stdlib.h>
#include <string.h>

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

static u32 helper_file_crc(const char *path) {
    size_t sz = mock_vfs_get_file_size(path);
    if (sz == 0) return 0;
    u8 *buf = (u8 *)malloc(sz);
    mock_vfs_read_file(path, buf, sz, NULL);
    u32 c = crc32_le(0, buf, sz);
    free(buf);
    return c;
}

static u32 helper_calc_checksum(const void *data, size_t len, size_t skip_offset) {
    const u8 *bytes = (const u8 *)data;
    u32 hash = 0x811c9dc5; /* FNV-1a 32-bit offset basis */
    for (size_t i = 0; i < len; ++i) {
        if (i >= skip_offset && i < skip_offset + 4) continue;
        hash ^= bytes[i];
        hash *= 0x01000193; /* FNV prime */
    }
    return hash;
}

static void helper_stage_external_db(const char *db, u32 num_games, u32 num_sessions, u32 gen_id, u32 paired_crc) {
    char gpath[256], spath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);

    GameRegistryHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = GAMEDIARY_MAGIC;
    hdr.version = 3;
    hdr.num_entries = num_games;
    hdr.next_uid = num_games + 1;
    hdr.ready_flag = GAMEDIARY_MAGIC;
    hdr.reserved[0] = gen_id;
    hdr.reserved[1] = paired_crc;
    hdr.checksum = helper_calc_checksum(&hdr, sizeof(hdr), offsetof(GameRegistryHeader, checksum));

    size_t g_sz = sizeof(GameRegistryHeader) + (size_t)num_games * sizeof(GameEntry) + sizeof(GameRegistryHeader);
    u8 *gbuf = (u8 *)malloc(g_sz);
    memset(gbuf, 0, g_sz);

    memcpy(gbuf, &hdr, sizeof(GameRegistryHeader));

    for (u32 i = 0; i < num_games; i++) {
        GameEntry ge;
        memset(&ge, 0, sizeof(ge));
        ge.uid = i + 1;
        snprintf(ge.game_id, sizeof(ge.game_id), "ULES%05u", (unsigned int)(i + 1));
        snprintf(ge.game_name, sizeof(ge.game_name), "Test Game %u", (unsigned int)(i + 1));
        memcpy(gbuf + sizeof(GameRegistryHeader) + i * sizeof(GameEntry), &ge, sizeof(GameEntry));
    }

    /* Trailing header */
    memcpy(gbuf + sizeof(GameRegistryHeader) + num_games * sizeof(GameEntry), &hdr, sizeof(GameRegistryHeader));

    mock_vfs_write_file(gpath, gbuf, g_sz);
    free(gbuf);

    /* Sessions */
    if (num_sessions > 0) {
        size_t s_sz = (size_t)num_sessions * sizeof(SessionEntry);
        u8 *sbuf = (u8 *)malloc(s_sz);
        memset(sbuf, 0, s_sz);
        for (u32 s = 0; s < num_sessions; s++) {
            SessionEntry se;
            memset(&se, 0, sizeof(se));
            se.game_uid = (s % (num_games > 0 ? num_games : 1)) + 1;
            se.duration = 60 * (s + 1);
            se.timestamp = 1700000000 + s * 100;
            memcpy(sbuf + s * sizeof(SessionEntry), &se, sizeof(SessionEntry));
        }
        mock_vfs_write_file(spath, sbuf, s_sz);
        free(sbuf);
    } else {
        mock_vfs_write_file(spath, "", 0);
    }
}

TEST_CASE(test_recovery_external_valid_import) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Stage external DB with generation_id = 0, paired_crc = 0, 2 games, 0 sessions */
    helper_stage_external_db(db, 2, 0, 0, 0);

    RecoveryResult res;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(res.generation_id, 1);
    ASSERT_EQ(res.games_count, 2);

    /* Verify backup.manifest and snapshots created */
    char bman_path[256], gbak[256], sbak[256], mpath[256];
    snprintf(bman_path, sizeof(bman_path), "%s/backup.manifest", db);
    snprintf(gbak, sizeof(gbak), "%s/games.gen_1.bak", db);
    snprintf(sbak, sizeof(sbak), "%s/sessions.gen_1.bak", db);
    snprintf(mpath, sizeof(mpath), "%s/consolidation.manifest", db);

    ASSERT_TRUE(mock_vfs_file_exists(bman_path));
    ASSERT_TRUE(mock_vfs_file_exists(gbak));
    ASSERT_TRUE(mock_vfs_file_exists(sbak));
    ASSERT_TRUE(mock_vfs_file_exists(mpath));

    /* Verify header in games.dat stamped with generation_id = 1 */
    char gpath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    GameRegistryHeader read_hdr;
    mock_vfs_read_file(gpath, &read_hdr, sizeof(read_hdr), NULL);
    ASSERT_EQ(read_hdr.reserved[0], 1);
    ASSERT_EQ(read_hdr.checksum, helper_calc_checksum(&read_hdr, sizeof(read_hdr), offsetof(GameRegistryHeader, checksum)));
}

TEST_CASE(test_recovery_external_with_existing_sessions) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* First establish generation 1 */
    helper_stage_external_db(db, 1, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Now external Homebrew import updates database with 3 games and 5 sessions (generation_id = 0) */
    helper_stage_external_db(db, 3, 5, 0, 0);

    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(res2.generation_id, 2); /* Monotonically advanced to 2 */
    ASSERT_EQ(res2.games_count, 3);
    ASSERT_EQ(res2.sessions_count, 5); /* Confirms session count reported accurately */

    /* Verify both Gen 1 and Gen 2 backups exist (preservation) */
    char gbak1[256], gbak2[256], sbak2[256], bman_path[256];
    snprintf(gbak1, sizeof(gbak1), "%s/games.gen_1.bak", db);
    snprintf(gbak2, sizeof(gbak2), "%s/games.gen_2.bak", db);
    snprintf(sbak2, sizeof(sbak2), "%s/sessions.gen_2.bak", db);
    snprintf(bman_path, sizeof(bman_path), "%s/backup.manifest", db);

    ASSERT_TRUE(mock_vfs_file_exists(gbak1));
    ASSERT_TRUE(mock_vfs_file_exists(gbak2));
    ASSERT_TRUE(mock_vfs_file_exists(sbak2));

    /* Backup manifest now points to gen 2 */
    BackupManifest bman;
    u8 bmraw[64];
    mock_vfs_read_file(bman_path, bmraw, 64, NULL);
    backup_manifest_unpack(bmraw, &bman);
    ASSERT_EQ(bman.generation_id, 2);
}

TEST_CASE(test_recovery_external_games_dat_truncated) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Establish generation 1 backup first */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Stage truncated games.dat */
    helper_stage_external_db(db, 3, 0, 0, 0);
    char gpath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    size_t sz = mock_vfs_get_file_size(gpath);
    u8 *buf = (u8 *)malloc(sz);
    mock_vfs_read_file(gpath, buf, sz, NULL);
    mock_vfs_write_file(gpath, buf, sz - 30); /* Cut off trailing bytes */
    free(buf);

    /* Recovery must reject corrupt games.dat and restore previous stable Gen 1 */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_TIER2_RESTORE);
    ASSERT_EQ(res2.generation_id, 1);
}

TEST_CASE(test_recovery_external_sessions_dat_truncated) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Establish generation 1 backup first */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Stage valid games.dat but sessions.dat with non-multiple of 12 */
    helper_stage_external_db(db, 2, 0, 0, 0);
    char spath[256];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    mock_vfs_write_file(spath, "123456789012345", 15); /* 15 bytes */

    /* Recovery must reject and restore previous stable Gen 1 */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_TIER2_RESTORE);
    ASSERT_EQ(res2.generation_id, 1);
}

TEST_CASE(test_recovery_external_invalid_checksum) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Establish generation 1 backup first */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Stage external DB with corrupted checksum in header */
    helper_stage_external_db(db, 2, 0, 0, 0);
    char gpath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    GameRegistryHeader hdr;
    mock_vfs_read_file(gpath, &hdr, sizeof(hdr), NULL);
    hdr.checksum = 0xDEADBEEF;
    SceUID fd = sceIoOpen(gpath, PSP_O_RDWR, 0777);
    sceIoWrite(fd, &hdr, sizeof(hdr));
    sceIoClose(fd);

    /* Recovery must reject and restore previous stable Gen 1 */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_TIER2_RESTORE);
    ASSERT_EQ(res2.generation_id, 1);
}

TEST_CASE(test_recovery_external_duplicate_uid) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Establish generation 1 backup first */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Stage external DB with duplicate UID in entries */
    char gpath[256], spath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);

    GameRegistryHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = GAMEDIARY_MAGIC;
    hdr.version = 3;
    hdr.num_entries = 2;
    hdr.next_uid = 3;
    hdr.ready_flag = GAMEDIARY_MAGIC;
    hdr.checksum = helper_calc_checksum(&hdr, sizeof(hdr), offsetof(GameRegistryHeader, checksum));

    size_t g_sz = sizeof(GameRegistryHeader) + 2 * sizeof(GameEntry) + sizeof(GameRegistryHeader);
    u8 *gbuf = (u8 *)malloc(g_sz);
    memset(gbuf, 0, g_sz);
    memcpy(gbuf, &hdr, sizeof(GameRegistryHeader));

    /* Entry 0: UID = 1 */
    GameEntry ge1;
    memset(&ge1, 0, sizeof(ge1));
    ge1.uid = 1;
    strncpy(ge1.game_id, "ULES00001", sizeof(ge1.game_id) - 1);
    memcpy(gbuf + sizeof(GameRegistryHeader), &ge1, sizeof(GameEntry));

    /* Entry 1: UID = 1 (DUPLICATE!) */
    GameEntry ge2;
    memset(&ge2, 0, sizeof(ge2));
    ge2.uid = 1;
    strncpy(ge2.game_id, "ULES00002", sizeof(ge2.game_id) - 1);
    memcpy(gbuf + sizeof(GameRegistryHeader) + sizeof(GameEntry), &ge2, sizeof(GameEntry));

    /* Trailing header */
    memcpy(gbuf + sizeof(GameRegistryHeader) + 2 * sizeof(GameEntry), &hdr, sizeof(GameRegistryHeader));
    mock_vfs_write_file(gpath, gbuf, g_sz);
    free(gbuf);
    mock_vfs_write_file(spath, "", 0);

    /* Recovery must detect duplicate UID and revert to Gen 1 */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_TIER2_RESTORE);
    ASSERT_EQ(res2.generation_id, 1);
}

TEST_CASE(test_recovery_external_orphan_session) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Establish generation 1 backup first */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Stage external DB with games uid=1 and uid=2 */
    helper_stage_external_db(db, 2, 0, 0, 0);

    /* But sessions.dat has an orphan session referencing game_uid = 999 */
    char spath[256];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    SessionEntry se;
    memset(&se, 0, sizeof(se));
    se.game_uid = 999;
    se.duration = 60;
    se.timestamp = 1700000000;
    mock_vfs_write_file(spath, &se, sizeof(se));

    /* Recovery must detect orphan session and revert to Gen 1 */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_TIER2_RESTORE);
    ASSERT_EQ(res2.generation_id, 1);
}

TEST_CASE(test_recovery_external_interrupted_during_staging_snapshot) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Establish generation 1 backup first */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Stage valid external database with 3 games */
    helper_stage_external_db(db, 3, 0, 0, 0);

    /* Simulate failure during staged copy */
    mock_set_fail_rename(1);
    RecoveryResult res2;
    int ret = recovery_manager_check_and_recover(db, jr, &res2);
    mock_set_fail_rename(0);

    /* Staging failure must leave games.gen_1.bak intact and clean .tmp */
    ASSERT_TRUE(ret != GDIARY_OK || res2.status == RECOVERY_TIER2_RESTORE);
    char gbak1[256], gbak2[256], gbak2_tmp[256];
    snprintf(gbak1, sizeof(gbak1), "%s/games.gen_1.bak", db);
    snprintf(gbak2, sizeof(gbak2), "%s/games.gen_2.bak", db);
    snprintf(gbak2_tmp, sizeof(gbak2_tmp), "%s/games.gen_2.bak.tmp", db);
    ASSERT_TRUE(mock_vfs_file_exists(gbak1));
    ASSERT_FALSE(mock_vfs_file_exists(gbak2));
    ASSERT_FALSE(mock_vfs_file_exists(gbak2_tmp));

    /* Next boot without failure successfully adopts the external database */
    RecoveryResult res3;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res3), GDIARY_OK);
    ASSERT_EQ(res3.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(res3.generation_id, 2);
}

TEST_CASE(test_recovery_external_interrupted_after_snapshot_recovers_new_gen) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Establish generation 1 backup first */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Stage external database with 152 games and 131 sessions */
    helper_stage_external_db(db, 152, 131, 0, 0);

    /* Stage snapshot games.gen_2.bak, sessions.gen_2.bak and backup.manifest (Gen 2) */
    char gpath[256], spath[256], bman_path[256], gbak2[256], sbak2[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    snprintf(bman_path, sizeof(bman_path), "%s/backup.manifest", db);
    snprintf(gbak2, sizeof(gbak2), "%s/games.gen_2.bak", db);
    snprintf(sbak2, sizeof(sbak2), "%s/sessions.gen_2.bak", db);

    size_t g_sz = mock_vfs_get_file_size(gpath);
    u8 *gbuf = (u8 *)malloc(g_sz);
    mock_vfs_read_file(gpath, gbuf, g_sz, NULL);
    mock_vfs_write_file(gbak2, gbuf, g_sz);
    free(gbuf);

    size_t s_sz = mock_vfs_get_file_size(spath);
    u8 *sbuf = (u8 *)malloc(s_sz);
    mock_vfs_read_file(spath, sbuf, s_sz, NULL);
    mock_vfs_write_file(sbak2, sbuf, s_sz);
    free(sbuf);

    BackupManifest bman2;
    memset(&bman2, 0, sizeof(bman2));
    bman2.magic = BACKUP_MANIFEST_MAGIC;
    bman2.format_version = 1;
    bman2.manifest_size = BACKUP_MANIFEST_SIZE;
    bman2.generation_id = 2;
    bman2.games_size = (u32)g_sz;
    bman2.sessions_size = (u32)s_sz;
    bman2.games_bak_crc = helper_file_crc(gbak2);
    bman2.sessions_bak_crc = helper_file_crc(sbak2);
    u8 bmraw[64];
    backup_manifest_pack(&bman2, bmraw);
    mock_vfs_write_file(bman_path, bmraw, 64);

    /* Corrupt games.dat headers as if power was lost during header write */
    mock_vfs_write_file(gpath, "CORRUPT_HEADER_HALF_WRITTEN", 28);

    /* Next recovery must detect corrupt games.dat, consult backup.manifest (Gen 2),
     * and RESTORE the new imported data (Gen 2) from games.gen_2.bak! */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_TIER2_RESTORE);
    ASSERT_EQ(res2.generation_id, 2);
    ASSERT_EQ(res2.games_count, 152);
    ASSERT_EQ(res2.sessions_count, 131);

    /* Destination files must now be restored to complete 152 games and 131 sessions */
    ASSERT_EQ(mock_vfs_get_file_size(gpath), g_sz);
    ASSERT_EQ(mock_vfs_get_file_size(spath), s_sz);

    /* Verify restored header num_entries */
    GameRegistryHeader restored_hdr;
    mock_vfs_read_file(gpath, &restored_hdr, sizeof(restored_hdr), NULL);
    ASSERT_EQ(restored_hdr.num_entries, 152);
}

TEST_CASE(test_recovery_external_interrupted_before_consolidation_manifest) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Adopt external database to Gen 1 */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Remove consolidation.manifest to simulate interruption before manifest write */
    char mpath[256];
    snprintf(mpath, sizeof(mpath), "%s/consolidation.manifest", db);
    sceIoRemove(mpath);
    ASSERT_FALSE(mock_vfs_file_exists(mpath));

    /* Next boot: REC-09 detects stable Gen 1 matching backup.manifest and regenerates consolidation.manifest */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(res2.generation_id, 1);
    ASSERT_TRUE(mock_vfs_file_exists(mpath));
}

TEST_CASE(test_recovery_external_interrupted_during_consolidation_manifest) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Adopt external database to Gen 1 */
    helper_stage_external_db(db, 2, 0, 0, 0);
    RecoveryResult res1;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res1), GDIARY_OK);
    ASSERT_EQ(res1.generation_id, 1);

    /* Write corrupted consolidation.manifest (interrupted write) */
    char mpath[256];
    snprintf(mpath, sizeof(mpath), "%s/consolidation.manifest", db);
    mock_vfs_write_file(mpath, "CORRUPT_MANIFEST_GARBAGE_BYTES_012345678901234567890123456789012", 64);

    /* Next boot: REC-09 detects invalid manifest, regenerates valid consolidation.manifest */
    RecoveryResult res2;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res2), GDIARY_OK);
    ASSERT_EQ(res2.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(res2.generation_id, 1);

    ConsolidationManifest cman;
    u8 mraw[64];
    mock_vfs_read_file(mpath, mraw, 64, NULL);
    ASSERT_EQ(consolidation_manifest_unpack(mraw, &cman), GDIARY_OK);
    ASSERT_EQ(cman.generation_id, 1);
}

TEST_CASE(test_recovery_external_games_dat_error_matrix) {
    mock_vfs_reset();
    const char *db = "ms0:/ext_err";
    const char *jr = "ms0:/ext_err/journals";
    const char *gpath = "ms0:/ext_err/games.dat";
    const char *spath = "ms0:/ext_err/sessions.dat";
    RecoveryResult res;

    /* Helper: establish Gen 1 backup so subsequent corruptions hit validate_paired_db_coherent() */
    helper_stage_external_db(db, 2, 0, 0, 0);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.generation_id, 1);

    /* 1. games.dat removed -> TIER2_RESTORE */
    sceIoRemove(gpath);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 2. games.dat smaller than header -> TIER2_RESTORE */
    mock_vfs_write_file(gpath, "BAD", 3);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 3. Bad primary magic -> TIER2_RESTORE */
    u8 hdr[64];
    memset(hdr, 0, sizeof(hdr));
    put_le32(&hdr[0], 0xDEADBEEF);
    mock_vfs_write_file(gpath, hdr, sizeof(hdr));
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 4. Unsupported version (!= 3) -> TIER2_RESTORE */
    put_le32(&hdr[0], 0x4D414747); /* 'GGAM' */
    put_le32(&hdr[4], 2);
    mock_vfs_write_file(gpath, hdr, sizeof(hdr));
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 5. Incomplete write (ready_flag != 0x52454144) -> TIER2_RESTORE */
    put_le32(&hdr[4], 3);
    put_le32(&hdr[12], 0);
    mock_vfs_write_file(gpath, hdr, sizeof(hdr));
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 6. Valid quick-header with num_entries == 0 and unexpected size 48B -> validate_external_database L242-245 -> TIER2_RESTORE */
    u8 zero_hdr[48];
    memset(zero_hdr, 0, sizeof(zero_hdr));
    GameRegistryHeader zhdr;
    memset(&zhdr, 0, sizeof(zhdr));
    zhdr.magic = GAMEDIARY_MAGIC;
    zhdr.version = 3;
    zhdr.num_entries = 0;
    zhdr.next_uid = 1;
    zhdr.ready_flag = GAMEDIARY_MAGIC;
    zhdr.checksum = helper_calc_checksum(&zhdr, sizeof(zhdr), offsetof(GameRegistryHeader, checksum));
    memcpy(zero_hdr, &zhdr, sizeof(zhdr));
    mock_vfs_write_file(gpath, zero_hdr, sizeof(zero_hdr));
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 7. Valid quick-header (num_entries == 1, generation_id == 0) with mismatched trailing header -> L269-271 -> TIER2_RESTORE */
    helper_stage_external_db(db, 1, 0, 0, 0);
    size_t gsz = mock_vfs_get_file_size(gpath);
    u8 *gbuf = (u8 *)malloc(gsz);
    mock_vfs_read_file(gpath, gbuf, gsz, NULL);
    put_le32(&gbuf[sizeof(GameRegistryHeader) + sizeof(GameEntry) + 8], 99); /* corrupt trailing num_entries only */
    mock_vfs_write_file(gpath, gbuf, gsz);
    free(gbuf);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 8. Valid quick-header (num_entries == 1) with empty game_id -> L314-317 -> TIER2_RESTORE */
    helper_stage_external_db(db, 1, 0, 0, 0);
    gsz = mock_vfs_get_file_size(gpath);
    gbuf = (u8 *)malloc(gsz);
    mock_vfs_read_file(gpath, gbuf, gsz, NULL);
    memset(&gbuf[sizeof(GameRegistryHeader) + 4], 0, 16); /* clear game_id */
    mock_vfs_write_file(gpath, gbuf, gsz);
    free(gbuf);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 9. Valid games.dat + session duration >= 1000000000U -> L375-378 -> TIER2_RESTORE */
    helper_stage_external_db(db, 1, 1, 0, 0);
    u8 sbad[12];
    mock_vfs_read_file(spath, sbad, 12, NULL);
    put_le32(&sbad[4], 1000000000U); /* absurd duration */
    mock_vfs_write_file(spath, sbad, 12);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 10. Valid games.dat + sessions.dat misaligned size -> TIER2_RESTORE */
    helper_stage_external_db(db, 1, 0, 0, 0);
    mock_vfs_write_file(spath, "MISALIGN", 8);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 11. Zero-malloc validation: OOM on malloc MUST NOT prevent adopting a valid external DB */
    helper_stage_external_db(db, 1, 1, 0, 0);
    mock_set_fail_malloc(1);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    mock_set_fail_malloc(0);
    ASSERT_EQ(res.status, RECOVERY_STABLE_GEN);

    helper_stage_external_db(db, 1, 1, 0, 0);
    mock_set_fail_malloc_skip(1, 1);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    mock_set_fail_malloc(0);
    ASSERT_EQ(res.status, RECOVERY_STABLE_GEN);

    /* 12. Write/rename failures during adopt_external_database_transactional -> RECOVERY_FAILED (NEVER destructive Tier 2!) */
    helper_stage_external_db(db, 1, 1, 0, 0);
    mock_set_fail_write(1);
    ASSERT_TRUE(recovery_manager_check_and_recover(db, jr, &res) != GDIARY_OK);
    mock_set_fail_write(0);
    ASSERT_EQ(res.status, RECOVERY_FAILED);

    helper_stage_external_db(db, 1, 1, 0, 0);
    mock_set_fail_write_skip(1, 1); /* gbak_tmp ok, sbak_tmp write fails */
    ASSERT_TRUE(recovery_manager_check_and_recover(db, jr, &res) != GDIARY_OK);
    mock_set_fail_write_skip(0, 0);
    ASSERT_EQ(res.status, RECOVERY_FAILED);

    helper_stage_external_db(db, 1, 1, 0, 0);
    mock_set_fail_rename(1);
    ASSERT_TRUE(recovery_manager_check_and_recover(db, jr, &res) != GDIARY_OK);
    mock_set_fail_rename(0);
    ASSERT_EQ(res.status, RECOVERY_FAILED);

    /* 13. PSP additions desync: valid 12B session appended while games.dat stays at Gen 1 -> L626-627 */
    helper_stage_external_db(db, 1, 0, 0, 0);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    u8 psp_sess[12];
    put_le32(&psp_sess[0], 1);
    put_le32(&psp_sess[4], 120);
    put_le32(&psp_sess[8], 1700000000U);
    mock_vfs_write_file(spath, psp_sess, 12);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_STABLE_GEN);

    /* 14. Corrupt sessions.dat while games.dat stays at Gen 1 -> check_psp_additions fails L612 -> TIER2_RESTORE */
    mock_vfs_write_file(spath, "BAD_SESS", 8);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    ASSERT_EQ(res.status, RECOVERY_TIER2_RESTORE);

    /* 15. Empty sessions.dat (0B) with matching backup.manifest & nonzero paired_sessions_crc -> L614 */
    helper_stage_external_db(db, 1, 1, 0, 0);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);
    mock_vfs_write_file(spath, "", 0);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);

    /* 16. Corrupt backup.manifest & consolidation.manifest -> exercises manifest fallback branches */
    char bmpath[256], cmpath[256];
    snprintf(bmpath, sizeof(bmpath), "%s/backup.manifest", db);
    snprintf(cmpath, sizeof(cmpath), "%s/consolidation.manifest", db);
    u8 bad_man[64];
    memset(bad_man, 0xFF, sizeof(bad_man));
    mock_vfs_write_file(bmpath, bad_man, sizeof(bad_man));
    mock_vfs_write_file(cmpath, bad_man, sizeof(bad_man));
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &res), GDIARY_OK);

    /* 17. validate_external_database & calc_file_crc mid-stream read failures (L78, L259-261, L289-291, L349-352, L466-468) */
    extern void mock_set_fail_read_skip(int skip, int count);
    for (int rskip = 1; rskip <= 12; rskip++) {
        helper_stage_external_db(db, 1, 1, 0, 0);
        mock_set_fail_read_skip(rskip, 1);
        recovery_manager_check_and_recover(db, jr, &res);
        mock_set_fail_read_skip(0, 0);
    }
}

void run_recovery_manager_tests(void) {
    RUN_TEST(test_recovery_clean_init);
    RUN_TEST(test_recovery_stable_gen_and_regen_manifest);
    RUN_TEST(test_recovery_roll_forward_restore_intent);
    RUN_TEST(test_recovery_tier2_backup_restore);
    RUN_TEST(test_recovery_tier3_rebuild_from_journals);
    RUN_TEST(test_recovery_null_args);
    RUN_TEST(test_recovery_external_valid_import);
    RUN_TEST(test_recovery_external_with_existing_sessions);
    RUN_TEST(test_recovery_external_games_dat_truncated);
    RUN_TEST(test_recovery_external_sessions_dat_truncated);
    RUN_TEST(test_recovery_external_invalid_checksum);
    RUN_TEST(test_recovery_external_duplicate_uid);
    RUN_TEST(test_recovery_external_orphan_session);
    RUN_TEST(test_recovery_external_interrupted_during_staging_snapshot);
    RUN_TEST(test_recovery_external_interrupted_after_snapshot_recovers_new_gen);
    RUN_TEST(test_recovery_external_interrupted_before_consolidation_manifest);
    RUN_TEST(test_recovery_external_interrupted_during_consolidation_manifest);
    RUN_TEST(test_recovery_external_games_dat_error_matrix);
}
