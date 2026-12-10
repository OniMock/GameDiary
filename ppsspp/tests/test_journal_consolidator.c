/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Journal Consolidator Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "journal_consolidator.h"
#include "journal_engine.h"
#include "recovery_manager.h"
#include "tracker_core.h"
#include "mock_pspkernel.h"
#include "journal_serialization.h"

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

static void write_jrn_record(const char *path, u64 seq, u64 sid, u32 dur, u32 sstart) {
    JournalRecordV2 rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq_num = seq;
    rec.session_id = sid;
    rec.slice_duration_s = dur;
    rec.session_duration_s = dur;
    rec.session_start_ts = sstart;
    rec.wall_year = 2026; rec.wall_month = 11; rec.wall_day = 26;
    rec.wall_status = 0x01;
    rec.flags = JRNL_FLAG_NOMINAL;
    u8 raw[64];
    journal_record_v2_pack(&rec, raw);

    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    ASSERT_TRUE(fd >= 0);
    ASSERT_EQ(sceIoWrite(fd, raw, 64), 64);
    sceIoClose(fd);
}

TEST_CASE(test_b3_has_pending_work_read_only_and_boot_recovery) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";
    sceIoMkdir("ms0:/PSP", 0777);
    sceIoMkdir("ms0:/PSP/COMMON", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary", 0777);
    sceIoMkdir(db, 0777);
    sceIoMkdir(jr, 0777);

    /* T-B3-01/02/08: Clean init stays gen=1 (no spurious gen=1->2 bump) */
    RecoveryResult rr;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rr), GDIARY_OK);
    ASSERT_EQ(rr.status, RECOVERY_CLEAN_INIT);
    ASSERT_EQ(rr.generation_id, 1U);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);

    /* 2nd recovery call in same state stays STABLE_GEN gen=1 */
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rr), GDIARY_OK);
    ASSERT_EQ(rr.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rr.generation_id, 1U);

    /* Simulate crash with pending 30s slice (<60s) + partial torn 16 bytes on tail (T-B3-04) */
    char jpath_a[256];
    snprintf(jpath_a, sizeof(jpath_a), "%s/jrn_ULUS10160.dat", jr);
    write_jrn_record(jpath_a, 1, 1, 30, 1700000100);
    SceUID tfd = sceIoOpen(jpath_a, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    ASSERT_TRUE(tfd >= 0);
    u8 torn[16] = {0xAA};
    sceIoWrite(tfd, torn, 16);
    sceIoClose(tfd);
    size_t sz_before = mock_vfs_get_file_size(jpath_a);
    ASSERT_EQ(sz_before, 80U);

    /* has_pending_work() MUST return 1 WITHOUT modifying/truncating jrn_ULUS10160.dat! */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);
    ASSERT_EQ(mock_vfs_get_file_size(jpath_a), 80U);

    /* Autonomous tracker_core_init() consolidates pending 30s and repairs torn tail */
    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);
    ASSERT_EQ(mock_vfs_get_file_size(jpath_a), 64U); /* Tail repaired */

    char spath[256];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    ASSERT_EQ(mock_vfs_get_file_size(spath), 12U); /* 30s short session consolidated! */

    /* T-B3-03/11/14: 2nd boot without new records has_pending_work==0 & no duplication */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);
    TrackerCore core2;
    ASSERT_EQ(tracker_core_init_ex(&core2, db, jr, 1), GDIARY_OK);
    ASSERT_EQ(mock_vfs_get_file_size(spath), 12U);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);
}

TEST_CASE(test_b3_multi_game_aba_corrupt_tail_and_storage_fail) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";
    sceIoMkdir("ms0:/PSP", 0777);
    sceIoMkdir("ms0:/PSP/COMMON", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary", 0777);
    sceIoMkdir(db, 0777);
    sceIoMkdir(jr, 0777);

    RecoveryResult rr;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rr), GDIARY_OK);

    /* T-B3-05/06/07/09/12/13: Game A (sid=1, 2x30s + bad CRC tail) + Game B (sid=2, 30s) + Game A (sid=3, 30s) */
    char jpath_a[256], jpath_b[256];
    snprintf(jpath_a, sizeof(jpath_a), "%s/jrn_ULUS10160.dat", jr);
    snprintf(jpath_b, sizeof(jpath_b), "%s/jrn_ULUS10235.dat", jr);
    write_jrn_record(jpath_a, 1, 1, 30, 1700001000);
    write_jrn_record(jpath_a, 2, 1, 30, 1700001000);
    write_jrn_record(jpath_a, 3, 3, 30, 1700002000);
    /* Append 64B corrupt CRC record at end of A */
    u8 bad_rec[64];
    memset(bad_rec, 0x55, 64);
    SceUID bfd = sceIoOpen(jpath_a, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    ASSERT_TRUE(bfd >= 0);
    sceIoWrite(bfd, bad_rec, 64);
    sceIoClose(bfd);

    write_jrn_record(jpath_b, 1, 2, 30, 1700001500);

    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);

    /* T-B3-10 / Storage fail during recovery: fails safely, pending remains 1 */
    ConsolidatorContext cctx;
    ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
    mock_set_fail_open(1);
    ASSERT_TRUE(journal_consolidator_run(&cctx) != GDIARY_OK);
    mock_set_fail_open(0);

    /* Now recover cleanly via tracker_core_init() */
    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);

    char spath[256];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    /* 3 distinct sessions (A1=60s, A2=30s, B1=30s) => 36 bytes */
    ASSERT_EQ(mock_vfs_get_file_size(spath), 36U);
    ASSERT_EQ(mock_vfs_get_file_size(jpath_a), 192U); /* Bad CRC tail truncated */

    /* Idempotency on repeat */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);
    ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_OK);
    ASSERT_EQ(mock_vfs_get_file_size(spath), 36U);
}

TEST_CASE(test_b5_consolidator_fallback_and_multi_day_idempotency) {
    mock_vfs_reset();
    mock_set_tz_offset_s(-3 * 3600);
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";
    sceIoMkdir("ms0:/PSP", 0777);
    sceIoMkdir("ms0:/PSP/COMMON", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary", 0777);
    sceIoMkdir(db, 0777);
    sceIoMkdir(jr, 0777);

    char jpath[256];
    snprintf(jpath, sizeof(jpath), "%s/jrn_ULUS10160.dat", jr);

    /* Record 1: session_start_ts == 0, wall_year=2026, wall_month=11, wall_day=26, 12:00:00 local (15:00:00 UTC) */
    JournalRecordV2 rec1;
    memset(&rec1, 0, sizeof(rec1));
    rec1.seq_num = 1;
    rec1.session_id = 1;
    rec1.wall_year = 2026;
    rec1.wall_month = 11;
    rec1.wall_day = 26;
    rec1.wall_hour = 12;
    rec1.wall_minute = 0;
    rec1.wall_second = 0;
    rec1.wall_status = 1;
    rec1.slice_duration_s = 30;
    rec1.session_duration_s = 30;
    rec1.session_start_ts = 0;
    rec1.flags = JRNL_FLAG_NOMINAL;
    u8 raw[64];
    journal_record_v2_pack(&rec1, raw);
    SceUID fd = sceIoOpen(jpath, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    ASSERT_TRUE(fd >= 0);
    ASSERT_EQ(sceIoWrite(fd, raw, 64), 64);
    sceIoClose(fd);

    /* Record 2: same game on next day with explicit session_start_ts */
    u32 day2_ts = (u32)(clock_provider_civil_to_epoch_us(2026, 11, 27, 15, 0, 0, 0) / 1000000ULL);
    write_jrn_record(jpath, 2, 2, 45, day2_ts);

    /* Pending work detected before consolidation */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);

    ConsolidatorContext cctx;
    ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_OK);

    /* Must have 2 sessions (24 bytes), and fallback timestamp must be exact Unix UTC 2026-11-26 15:00:00 */
    char spath[256];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    ASSERT_EQ(mock_vfs_get_file_size(spath), 24U);
    u8 sbuf[24];
    size_t sout = 0;
    ASSERT_EQ(mock_vfs_read_file(spath, sbuf, sizeof(sbuf), &sout), 0);
    u32 ts1 = get_le32(&sbuf[8]);
    u32 ts2 = get_le32(&sbuf[20]);
    u32 expected_ts1 = (u32)(clock_provider_civil_to_epoch_us(2026, 11, 26, 15, 0, 0, 0) / 1000000ULL);
    ASSERT_EQ(ts1, expected_ts1);
    ASSERT_EQ(ts2, day2_ts);

    /* Multi-boot idempotency: has_pending_work == 0 and re-run keeps 24 bytes without duplication */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);
    ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_OK);
    ASSERT_EQ(mock_vfs_get_file_size(spath), 24U);

    mock_set_tz_offset_s(0);
}

TEST_CASE(test_consolidator_pending_work_edge_cases) {
    mock_vfs_reset();
    const char *db = "ms0:/db_pend";
    const char *jr = "ms0:/db_pend/journals";

    /* 1. Missing journals directory -> has_pending_work == 0 */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);

    /* 2. Empty/non-journal files ignored -> has_pending_work == 0 */
    sceIoMkdir("ms0:/db_pend", 0777);
    sceIoMkdir(jr, 0777);
    mock_vfs_write_file("ms0:/db_pend/journals/readme.txt", "hi", 2);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);

    /* 3. Valid pending .jrn file -> has_pending_work == 1 */
    JournalEngine eng;
    ASSERT_EQ(journal_engine_open(&eng, "ms0:/db_pend/journals/jrn_100.dat"), GDIARY_OK);
    JournalRecordV2 rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq_num = 1;
    rec.session_id = 100ULL;
    rec.session_start_ts = 1700000000;
    rec.slice_duration_s = 30;
    rec.session_duration_s = 30;
    rec.flags = JRNL_FLAG_NOMINAL;
    rec.wall_year = 2026;
    rec.wall_month = 11;
    rec.wall_day = 20;
    rec.wall_status = 0x01;
    ASSERT_EQ(journal_engine_append(&eng, &rec), GDIARY_OK);
    journal_engine_close(&eng);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);

    /* 4. Multi-session pending check + corrupt tail record in has_pending_work */
    rec.seq_num = 2;
    rec.session_id = 101ULL;
    ASSERT_EQ(journal_engine_open(&eng, "ms0:/db_pend/journals/jrn_100.dat"), GDIARY_OK);
    ASSERT_EQ(journal_engine_append(&eng, &rec), GDIARY_OK);
    journal_engine_close(&eng);
    /* Stage games.dat directly via VFS (without mutating global storage_init state) so found_game == 1 is reached */
    u8 gbuf[32 + 96 + 32];
    memset(gbuf, 0, sizeof(gbuf));
    put_le32(&gbuf[0], 0x4D414747); /* 'GGAM' */
    put_le32(&gbuf[4], 3);          /* version */
    put_le32(&gbuf[8], 1);          /* num_entries */
    put_le32(&gbuf[12], 2);         /* next_uid */
    put_le32(&gbuf[16], 0x4D414747);
    put_le32(&gbuf[32], 1);         /* GameEntry.uid = 1 */
    memcpy(&gbuf[32 + 4], "100", 4);
    memcpy(&gbuf[32 + 96], &gbuf[0], 32);
    mock_vfs_write_file("ms0:/db_pend/games.dat", gbuf, sizeof(gbuf));
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);

    /* Consolidate clean journal into missing sessions.dat -> exercises append_or_update_session fallback (L247-253) */
    sceIoRemove("ms0:/db_pend/sessions.dat");
    ConsolidatorContext cctx;
    ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_OK);

    /* Recreate valid pending journal, append 64 corrupt bytes -> has_pending_work detects corrupt tail (L701) */
    ASSERT_EQ(journal_engine_open(&eng, "ms0:/db_pend/journals/jrn_100.dat"), GDIARY_OK);
    rec.seq_num = 3;
    rec.session_id = 102ULL;
    ASSERT_EQ(journal_engine_append(&eng, &rec), GDIARY_OK);
    journal_engine_close(&eng);
    u8 bad64[64];
    memset(bad64, 0xCC, sizeof(bad64));
    SceUID jfd = sceIoOpen("ms0:/db_pend/journals/jrn_100.dat", PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(jfd, bad64, sizeof(bad64));
    sceIoClose(jfd);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);

    /* dopen failure -> L596, and journal open failure -> L651-652 */
    mock_set_fail_dopen(1);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);
    mock_set_fail_dopen(0);

    mock_set_fail_open(10); /* fail games.dat / journal opens -> L651-652 */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);
    mock_set_fail_open(0);

    /* 5. Single-session clean pending work check without games.dat -> L738 (!found_game) */
    mock_vfs_reset();
    sceIoMkdir("ms0:/db_p5/journals", 0777);
    JournalEngine j5;
    ASSERT_EQ(journal_engine_open(&j5, "ms0:/db_p5/journals/jrn_100.dat"), GDIARY_OK);
    rec.seq_num = 1; rec.session_id = 1ULL; rec.session_start_ts = 1700000000;
    ASSERT_EQ(journal_engine_append(&j5, &rec), GDIARY_OK);
    journal_engine_close(&j5);
    ASSERT_EQ(journal_consolidator_has_pending_work("ms0:/db_p5", "ms0:/db_p5/journals"), 1);

    /* 5b. Fail PSP_O_RDWR on sessions.tmp in append_or_update_session -> L247-253 (skip 4 opens) */
    ConsolidatorContext c5;
    ASSERT_EQ(journal_consolidator_init(&c5, "ms0:/db_p5", "ms0:/db_p5/journals"), GDIARY_OK);
    mock_set_fail_open_skip(4, 1);
    ASSERT_EQ(journal_consolidator_run(&c5), GDIARY_OK);
    mock_set_fail_open_skip(0, 0);

    /* 6. Real games.dat via consolidator_run + single new session -> L751,
     *    then multi-session -> L724-725, then corrupt tail after matching session -> L757 */
    mock_vfs_reset();
    sceIoMkdir("ms0:/db_p6/journals", 0777);
    JournalEngine j6;
    ASSERT_EQ(journal_engine_open(&j6, "ms0:/db_p6/journals/jrn_ULUS10160.dat"), GDIARY_OK);
    rec.seq_num = 1; rec.session_id = 1ULL; rec.session_start_ts = 1700000000;
    ASSERT_EQ(journal_engine_append(&j6, &rec), GDIARY_OK);
    journal_engine_close(&j6);
    ConsolidatorContext c6;
    ASSERT_EQ(journal_consolidator_init(&c6, "ms0:/db_p6", "ms0:/db_p6/journals"), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&c6), GDIARY_OK);
    /* Corrupt tail only with matching session -> L757 */
    SceUID j6fd = sceIoOpen("ms0:/db_p6/journals/jrn_ULUS10160.dat", PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(j6fd, bad64, sizeof(bad64));
    sceIoClose(j6fd);
    ASSERT_EQ(journal_consolidator_has_pending_work("ms0:/db_p6", "ms0:/db_p6/journals"), 1);

    /* Single new session not in sessions.dat -> L751 */
    mock_vfs_reset();
    sceIoMkdir("ms0:/db_p7/journals", 0777);
    ASSERT_EQ(journal_engine_open(&j6, "ms0:/db_p7/journals/jrn_ULUS10160.dat"), GDIARY_OK);
    rec.seq_num = 1; rec.session_id = 1ULL; rec.session_start_ts = 1700000000;
    ASSERT_EQ(journal_engine_append(&j6, &rec), GDIARY_OK);
    journal_engine_close(&j6);
    ASSERT_EQ(journal_consolidator_init(&c6, "ms0:/db_p7", "ms0:/db_p7/journals"), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&c6), GDIARY_OK);
    ASSERT_EQ(journal_engine_open(&j6, "ms0:/db_p7/journals/jrn_ULUS10160.dat"), GDIARY_OK);
    rec.seq_num = 2; rec.session_id = 2ULL; rec.session_start_ts = 1700001000;
    ASSERT_EQ(journal_engine_append(&j6, &rec), GDIARY_OK);
    journal_engine_close(&j6);
    ASSERT_EQ(journal_consolidator_has_pending_work("ms0:/db_p7", "ms0:/db_p7/journals"), 1);
}

void run_journal_consolidator_tests(void) {
    RUN_TEST(test_consolidator_init_and_space);
    RUN_TEST(test_consolidator_psp_additions);
    RUN_TEST(test_consolidator_run_flow);
    RUN_TEST(test_consolidator_deduplication_and_update);
    RUN_TEST(test_consolidator_scenario_b_distinct_sessions_less_than_60s);
    RUN_TEST(test_b3_has_pending_work_read_only_and_boot_recovery);
    RUN_TEST(test_b3_multi_game_aba_corrupt_tail_and_storage_fail);
    RUN_TEST(test_b5_consolidator_fallback_and_multi_day_idempotency);
    RUN_TEST(test_consolidator_pending_work_edge_cases);
}
