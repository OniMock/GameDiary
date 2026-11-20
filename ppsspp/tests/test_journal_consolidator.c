/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Journal Consolidator Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "journal_consolidator.h"
#include "journal_engine.h"
#include "mock_pspkernel.h"

TEST_CASE(test_consolidator_init_and_space) {
    mock_vfs_reset();
    ConsolidatorContext ctx;

    ASSERT_EQ(journal_consolidator_init(NULL, NULL, NULL), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(journal_consolidator_init(&ctx, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);
    ASSERT_EQ(ctx.current_generation, 0);

    /* Space check success */
    ASSERT_EQ(journal_consolidator_check_space(&ctx), GDIARY_OK);

    /* Space check fail */
    mock_set_fail_open(1);
    ASSERT_EQ(journal_consolidator_check_space(&ctx), GDIARY_ERR_ENOSPC);
    ASSERT_EQ(journal_consolidator_check_space(NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_consolidator_psp_additions) {
    mock_vfs_reset();
    const char *spath = "ms0:/db/sessions.dat";

    u32 updated_crc = 0;
    int has_legit = 0;

    /* File not found */
    ASSERT_EQ(journal_consolidator_check_psp_additions(spath, 0x1234, &updated_crc, &has_legit), GDIARY_ERR_NOT_FOUND);

    /* Empty file */
    mock_vfs_write_file(spath, "", 0);
    ASSERT_EQ(journal_consolidator_check_psp_additions(spath, 0, &updated_crc, &has_legit), GDIARY_OK);
    ASSERT_EQ(updated_crc, 0);

    /* Corrupted file (not multiple of 12) */
    mock_vfs_write_file(spath, "12345678901", 11);
    ASSERT_EQ(journal_consolidator_check_psp_additions(spath, 0, &updated_crc, &has_legit), GDIARY_ERR_CORRUPT);

    /* Valid SessionEntry (12 bytes) */
    u8 raw_entry[12];
    put_le32(&raw_entry[0], 100);       /* game_uid */
    put_le32(&raw_entry[4], 300);       /* duration */
    put_le32(&raw_entry[8], 170000000); /* timestamp */
    mock_vfs_write_file(spath, raw_entry, 12);

    u32 entry_crc = journal_calc_crc32(raw_entry, 12);
    /* Matching CRC */
    ASSERT_EQ(journal_consolidator_check_psp_additions(spath, entry_crc, &updated_crc, &has_legit), GDIARY_OK);
    ASSERT_EQ(has_legit, 0);
    ASSERT_EQ(updated_crc, entry_crc);

    /* Mismatched CRC represents valid PSP addition */
    ASSERT_EQ(journal_consolidator_check_psp_additions(spath, 0x9999, &updated_crc, &has_legit), GDIARY_OK);
    ASSERT_EQ(has_legit, 1);
    ASSERT_EQ(updated_crc, entry_crc);

    /* Read failure */
    mock_set_fail_read(1);
    ASSERT_EQ(journal_consolidator_check_psp_additions(spath, 0, &updated_crc, &has_legit), GDIARY_ERR_IO);

    /* Lseek failure */
    mock_set_fail_lseek(1);
    ASSERT_EQ(journal_consolidator_check_psp_additions(spath, 0, &updated_crc, &has_legit), GDIARY_ERR_IO);

    /* Malloc failure */
    mock_set_fail_malloc(1);
    ASSERT_EQ(journal_consolidator_check_psp_additions(spath, 0, &updated_crc, &has_legit), GDIARY_ERR_NOMEM);

    ASSERT_EQ(journal_consolidator_check_psp_additions(NULL, 0, &updated_crc, &has_legit), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_consolidator_run_flow) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Create sample journal in journals dir */
    char jpath[256];
    snprintf(jpath, sizeof(jpath), "%s/jrn_1001.dat", jr);

    JournalEngine jeng;
    journal_engine_open(&jeng, jpath);
    JournalRecordV2 r1, r2;
    memset(&r1, 0, sizeof(r1));
    r1.seq_num = 1;
    r1.session_id = 1;
    r1.slice_duration_s = 30;
    r1.session_duration_s = 30;
    r1.wall_year = 2026;
    r1.wall_day = 18;
    journal_engine_append(&jeng, &r1);

    memset(&r2, 0, sizeof(r2));
    r2.seq_num = 2;
    r2.session_id = 1;
    r2.slice_duration_s = 30;
    r2.session_duration_s = 60;
    r2.wall_year = 2026;
    r2.wall_day = 18;
    journal_engine_append(&jeng, &r2);

    /* Record 3 from a new session to trigger inter-session transition */
    JournalRecordV2 r3;
    memset(&r3, 0, sizeof(r3));
    r3.seq_num = 3;
    r3.session_id = 2;
    r3.slice_duration_s = 45;
    r3.session_duration_s = 45;
    r3.wall_year = 2010; /* year < 2020 fallback branch */
    r3.wall_day = 18;
    journal_engine_append(&jeng, &r3);
    journal_engine_close(&jeng);

    /* Empty journal file in journals directory */
    char empty_jpath[256];
    snprintf(empty_jpath, sizeof(empty_jpath), "%s/jrn_9999.dat", jr);
    mock_vfs_write_file(empty_jpath, "", 0);

    /* Initialize and run consolidator */
    ConsolidatorContext ctx;
    ASSERT_EQ(journal_consolidator_init(&ctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&ctx), GDIARY_OK);

    ASSERT_EQ(ctx.current_generation, 1);
    ASSERT_EQ(ctx.games_updated, 1);
    ASSERT_EQ(ctx.sessions_consolidated, 2);

    /* Verify games.dat and sessions.dat exist in VFS */
    char gpath[256], spath[256], mpath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    snprintf(mpath, sizeof(mpath), "%s/consolidation.manifest", db);

    ASSERT_TRUE(mock_vfs_file_exists(gpath));
    ASSERT_TRUE(mock_vfs_file_exists(spath));
    ASSERT_TRUE(mock_vfs_file_exists(mpath));

    /* Run second consolidation to test generation backup creation */
    ASSERT_EQ(journal_consolidator_run(&ctx), GDIARY_OK);
    ASSERT_EQ(ctx.current_generation, 2);

    /* Backup files must exist */
    char gbak[256], sbak[256], bman[256];
    snprintf(gbak, sizeof(gbak), "%s/games.gen_1.bak", db);
    snprintf(sbak, sizeof(sbak), "%s/sessions.gen_1.bak", db);
    snprintf(bman, sizeof(bman), "%s/backup.manifest", db);
    ASSERT_TRUE(mock_vfs_file_exists(gbak));
    ASSERT_TRUE(mock_vfs_file_exists(sbak));
    ASSERT_TRUE(mock_vfs_file_exists(bman));

    /* Space check failure during run */
    mock_set_write_limit(1);
    ASSERT_EQ(journal_consolidator_run(&ctx), GDIARY_ERR_ENOSPC);
    mock_set_write_limit(0);

    /* Database desync check */
    u8 bad_ghdr[32];
    memset(bad_ghdr, 0, sizeof(bad_ghdr));
    put_le32(&bad_ghdr[0], 0x444D4147); /* MAGIC */
    put_le32(&bad_ghdr[28], 0x99999999); /* paired_sessions_crc at offset 28 */
    mock_vfs_write_file(gpath, bad_ghdr, sizeof(bad_ghdr));
    mock_vfs_write_file(spath, "corrupt", 7);
    ASSERT_EQ(journal_consolidator_run(&ctx), GDIARY_ERR_DESYNC);

    /* Test copy_file failure paths and get_file_crc malloc failure */
    /* Restore valid database */
    journal_consolidator_init(&ctx, db, jr);
    mock_vfs_write_file(gpath, bad_ghdr, 0); /* reset */
    journal_consolidator_run(&ctx); /* Gen 1 */

    /* Copy file destination open failure */
    mock_set_fail_open_skip(4, 1);
    journal_consolidator_run(&ctx);

    /* Copy file write failure */
    mock_set_fail_write_skip(1, 1);
    journal_consolidator_run(&ctx);

    /* Get file crc malloc failure */
    mock_set_fail_malloc_skip(1, 1);
    journal_consolidator_run(&ctx);

    ASSERT_EQ(journal_consolidator_run(NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_consolidator_deduplication_and_update) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    char gpath[256], spath[256], jpath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    snprintf(jpath, sizeof(jpath), "%s/jrn_ULUS10160.dat", jr);

    /* 1. Pre-populate games.dat with game_uid=1 and disc_id="ULUS10160" */
    u8 ghdr[32];
    memset(ghdr, 0, sizeof(ghdr));
    put_le32(&ghdr[0], 0x444D4147); /* MAGIC GAMD */
    put_le32(&ghdr[4], 3);          /* version 3 */
    put_le32(&ghdr[8], 1);          /* num_entries = 1 */
    put_le32(&ghdr[12], 2);         /* next_uid = 2 */
    put_le32(&ghdr[16], 0x444D4147);/* ready_flag */

    u8 gentry[96];
    memset(gentry, 0, sizeof(gentry));
    put_le32(&gentry[0], 1);        /* uid = 1 */
    strncpy((char *)&gentry[4], "ULUS10160", 15);
    strncpy((char *)&gentry[20], "GTA Vice City Stories", 63);

    /* Write games.dat (header + entry + trailing header) */
    u8 full_games[32 + 96 + 32];
    memcpy(&full_games[0], ghdr, 32);
    memcpy(&full_games[32], gentry, 96);
    memcpy(&full_games[32 + 96], ghdr, 32);
    mock_vfs_write_file(gpath, full_games, sizeof(full_games));

    /* 2. Pre-populate sessions.dat with a live session: uid=1, duration=60, timestamp=1700000000 */
    u8 live_sess[12];
    put_le32(&live_sess[0], 1);
    put_le32(&live_sess[4], 60);
    put_le32(&live_sess[8], 1700000000);
    mock_vfs_write_file(spath, live_sess, 12);

    /* 3. Create journal containing records for ULUS10160 with session_start_ts = 1700000000 and total duration = 120s */
    JournalEngine jeng;
    journal_engine_open(&jeng, jpath);
    JournalRecordV2 r1, r2;
    memset(&r1, 0, sizeof(r1));
    r1.seq_num = 1;
    r1.session_id = 1;
    r1.session_start_ts = 1700000000;
    r1.slice_duration_s = 60;
    r1.session_duration_s = 60;
    r1.wall_year = 2026;
    r1.wall_day = 18;
    journal_engine_append(&jeng, &r1);

    memset(&r2, 0, sizeof(r2));
    r2.seq_num = 2;
    r2.session_id = 1;
    r2.session_start_ts = 1700000000;
    r2.slice_duration_s = 60;
    r2.session_duration_s = 120;
    r2.wall_year = 2026;
    r2.wall_day = 18;
    journal_engine_append(&jeng, &r2);
    journal_engine_close(&jeng);

    /* 4. Run consolidator */
    ConsolidatorContext ctx;
    ASSERT_EQ(journal_consolidator_init(&ctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&ctx), GDIARY_OK);

    /* 5. Verify sessions.dat: Must NOT duplicate! Must be exactly 1 entry (12 bytes) with duration updated to 120 */
    size_t sz = mock_vfs_get_file_size(spath);
    ASSERT_EQ(sz, 12); /* Exactly 1 entry! */

    u8 read_back[12];
    size_t out_sz = 0;
    ASSERT_EQ(mock_vfs_read_file(spath, read_back, sizeof(read_back), &out_sz), 0);
    ASSERT_EQ(out_sz, 12);
    u32 read_uid = get_le32(&read_back[0]);
    u32 read_dur = get_le32(&read_back[4]);
    ASSERT_EQ(read_uid, 1);
    ASSERT_EQ(read_dur, 120); /* Duration updated to 120, zero duplication! */
}

TEST_CASE(test_consolidator_scenario_b_distinct_sessions_less_than_60s) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";
    char gpath[256], spath[256], jpath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    snprintf(jpath, sizeof(jpath), "%s/jrn_ULUS10160.dat", jr);

    /* 1. Stage games.dat */
    u8 ghdr[32];
    memset(ghdr, 0, sizeof(ghdr));
    put_le32(&ghdr[0], 0x444D4147);
    put_le32(&ghdr[4], 3);
    put_le32(&ghdr[8], 1);
    put_le32(&ghdr[12], 2);
    put_le32(&ghdr[16], 0x444D4147);
    put_le32(&ghdr[24], 1);

    u8 gentry[96];
    memset(gentry, 0, sizeof(gentry));
    put_le32(&gentry[0], 1);
    strncpy((char *)&gentry[4], "ULUS10160", 15);
    strncpy((char *)&gentry[20], "GTA Vice City Stories", 63);

    u8 full_games[32 + 96 + 32];
    memcpy(&full_games[0], ghdr, 32);
    memcpy(&full_games[32], gentry, 96);
    memcpy(&full_games[32 + 96], ghdr, 32);
    mock_vfs_write_file(gpath, full_games, sizeof(full_games));

    /* 2. Pre-populate sessions.dat with first session at T = 1700000000, duration = 60s */
    u8 live_sess[12];
    put_le32(&live_sess[0], 1);
    put_le32(&live_sess[4], 60);
    put_le32(&live_sess[8], 1700000000);
    mock_vfs_write_file(spath, live_sess, 12);

    /* 3. Journal records a NEW distinct session started only 10s later (T = 1700000010, < 60s difference!) */
    JournalEngine jeng;
    journal_engine_open(&jeng, jpath);
    JournalRecordV2 r1;
    memset(&r1, 0, sizeof(r1));
    r1.seq_num = 1;
    r1.session_id = 2;              /* Distinct session ID */
    r1.session_start_ts = 1700000010; /* Distinct start timestamp: 10s later */
    r1.slice_duration_s = 60;
    r1.session_duration_s = 60;
    r1.wall_year = 2026;
    r1.wall_day = 18;
    journal_engine_append(&jeng, &r1);
    journal_engine_close(&jeng);

    /* 4. Run consolidator */
    ConsolidatorContext ctx;
    ASSERT_EQ(journal_consolidator_init(&ctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&ctx), GDIARY_OK);

    /* 5. Verify sessions.dat: Must preserve BOTH sessions (24 bytes) without confusing them! */
    size_t sz = mock_vfs_get_file_size(spath);
    ASSERT_EQ(sz, 24); /* Exactly 2 independent entries! */

    u8 read_back[24];
    size_t out_sz = 0;
    ASSERT_EQ(mock_vfs_read_file(spath, read_back, sizeof(read_back), &out_sz), 0);
    ASSERT_EQ(out_sz, 24);

    /* Session 1 */
    u32 uid1 = get_le32(&read_back[0]);
    u32 dur1 = get_le32(&read_back[4]);
    u32 ts1  = get_le32(&read_back[8]);
    ASSERT_EQ(uid1, 1);
    ASSERT_EQ(dur1, 60);
    ASSERT_EQ(ts1, 1700000000);

    /* Session 2 */
    u32 uid2 = get_le32(&read_back[12]);
    u32 dur2 = get_le32(&read_back[16]);
    u32 ts2  = get_le32(&read_back[20]);
    ASSERT_EQ(uid2, 1);
    ASSERT_EQ(dur2, 60);
    ASSERT_EQ(ts2, 1700000010);
}

void run_journal_consolidator_tests(void) {
    RUN_TEST(test_consolidator_init_and_space);
    RUN_TEST(test_consolidator_psp_additions);
    RUN_TEST(test_consolidator_run_flow);
    RUN_TEST(test_consolidator_deduplication_and_update);
    RUN_TEST(test_consolidator_scenario_b_distinct_sessions_less_than_60s);
}
