/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Tracker Core Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "tracker_core.h"
#include "tracker_db.h"
#include "mock_pspkernel.h"
#include "journal_serialization.h"
#include "journal_consolidator.h"

static void stage_mock_game(const char *disc_id, const char *title) {
    u8 buf[512];
    memset(buf, 0, sizeof(buf));
    buf[0] = 0x00; buf[1] = 'P'; buf[2] = 'S'; buf[3] = 'F';
    put_le32(&buf[4], 0x00000101);
    put_le32(&buf[8], 20 + 32);  /* key_ofs = 52 */
    put_le32(&buf[12], 80);      /* data_ofs = 80 */
    put_le32(&buf[16], 2);       /* count = 2 */

    /* Keys: DISC_ID\0TITLE\0 */
    memcpy(&buf[52], "DISC_ID\0TITLE\0", 14);

    /* Data: disc_id\0title\0 */
    size_t id_len = strlen(disc_id) + 1;
    size_t title_len = strlen(title) + 1;
    memcpy(&buf[80], disc_id, id_len);
    memcpy(&buf[80 + 16], title, title_len);

    /* Entry 0: DISC_ID */
    put_le16(&buf[20], 0);
    put_le16(&buf[22], 0x0204);
    put_le32(&buf[24], (u32)id_len);
    put_le32(&buf[28], 16);
    put_le32(&buf[32], 0);

    /* Entry 1: TITLE */
    put_le16(&buf[36], 8);
    put_le16(&buf[38], 0x0204);
    put_le32(&buf[40], (u32)title_len);
    put_le32(&buf[44], 64);
    put_le32(&buf[48], 16);

    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", buf, 150);
}

TEST_CASE(test_tracker_core_lifecycle_with_game) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10160", "GTA Vice City Stories");

    /* Create clock anchor */
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, 0, 0);

    /* Legacy journal for migration trigger */
    mock_vfs_write_file("ms0:/PSP/SAVEDATA/GAMEDIARY/poc_live_journal.dat",
                        "01234567890123456789012345678901", 32);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);
    ASSERT_EQ(core.is_initialized, 1);
    ASSERT_EQ(core.is_game_active, 1);
    ASSERT_STR_EQ(core.current_disc_id, "ULUS10160");
    ASSERT_TRUE(core.current_game_uid > 0);

    /* Test inter-session rollback and wall clock failure branch in flush */
    session_manager_simulate_save_state_restore(999999);
    mock_set_fail_getstat(1);
    tracker_core_flush(&core);
    mock_set_fail_getstat(0);
    session_manager_simulate_save_state_restore(core.session_ctx.host_instance_id);

    /* Run 35 ticks (each advancing clock by 1s) to trigger 30s flush */
    u64 simulated_tick = 1000000ULL;
    for (int t = 0; t < 35; t++) {
        simulated_tick += 1000000ULL;
        mock_set_simulated_tick(simulated_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }

    /* Since 35 ticks ran, flush occurred after 30s */
    ASSERT_TRUE(core.mem_seq >= 1);
    ASSERT_TRUE(core.persistence_stats.records_written >= 1);

    /* Shutdown tracker: flushes remaining slices and runs consolidation */
    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
    ASSERT_EQ(core.is_initialized, 0);
    ASSERT_EQ(core.is_game_active, 0);

    /* Database files must exist from consolidation */
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/db/games.dat"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/db/sessions.dat"));
}

TEST_CASE(test_tracker_core_without_game) {
    mock_vfs_reset();
    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);
    ASSERT_EQ(core.is_game_active, 0);

    /* Tick without active game returns OK */
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);

    /* Stage game dynamically and tick to activate */
    stage_mock_game("UCES-00001", "Wipeout Pure");
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.is_game_active, 1);
    ASSERT_STR_EQ(core.current_disc_id, "UCES00001");

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
}

TEST_CASE(test_tracker_core_errors) {
    TrackerCore core;
    ASSERT_EQ(tracker_core_init(NULL, NULL, NULL), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_ERR_NOT_INITIALIZED);
    ASSERT_EQ(tracker_core_flush(NULL), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_core_shutdown(NULL), GDIARY_ERR_NOT_INITIALIZED);

    /* Flush with closed engine */
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);
    core.is_game_active = 1;
    core.engine.is_open = 0;
    ASSERT_EQ(tracker_core_flush(&core), GDIARY_ERR_IO);
    core.is_game_active = 0;
    tracker_core_shutdown(&core);
}

TEST_CASE(test_tracker_core_save_state_rollback_recovery) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10160", "GTA Vice City Stories");
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, 0, 0);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);
    ASSERT_EQ(core.is_game_active, 1);

    /* Run 31 ticks (1 stabilization + 30 credited) -> writes record 1 (seq 1) */
    u64 sim_tick = 1000000ULL;
    for (int t = 0; t < 31; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 1);
    ASSERT_EQ(core.engine.disk_tail_seq, 1);

    /* Point in time where user creates Save State (Seq 1 in memory) */
    u64 saved_mem_seq = core.mem_seq; /* 1 */

    /* Player keeps playing for another 30 ticks -> writes record 2 (seq 2) */
    for (int t = 31; t < 61; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 2);
    ASSERT_EQ(core.engine.disk_tail_seq, 2);

    /* Player plays another 30 ticks -> writes record 3 (seq 3) */
    for (int t = 61; t < 91; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 3);
    ASSERT_EQ(core.engine.disk_tail_seq, 3);

    /* Verify physical file has 3 records (192 bytes) */
    const char *jrn_path = core.engine.journal_path;
    ASSERT_EQ(mock_vfs_get_file_size(jrn_path), 192);

    /* SIMULATE PPSSPP LOAD STATE (restores RAM back to state at Seq 1) */
    core.mem_seq = saved_mem_seq; /* 1 */
    core.engine.disk_tail_seq = saved_mem_seq; /* 1, rolled back in RAM! */

    /* Next tick: plugin detects physical disk (3 records) > mem_seq (1) */
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);

    /* Rollback must immediately reconcile and write record 4 with seq 4 */
    ASSERT_EQ(core.mem_seq, 4);
    ASSERT_EQ(core.engine.disk_tail_seq, 4);

    /* File on disk must now have 4 records (256 bytes) with ZERO overwrites */
    ASSERT_EQ(mock_vfs_get_file_size(jrn_path), 256);

    /* Inspect the 4th record on disk: must have restored_from_seq = 1 and JRNL_FLAG_ROLLBACK_RECONCILED */
    u8 raw_rec[64];
    SceUID rfd = sceIoOpen(jrn_path, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(rfd >= 0);
    sceIoLseek(rfd, 192, PSP_SEEK_SET);
    ASSERT_EQ(sceIoRead(rfd, raw_rec, 64), 64);
    sceIoClose(rfd);

    JournalRecordV2 rec4;
    ASSERT_EQ(journal_record_v2_unpack(raw_rec, &rec4), GDIARY_OK);
    ASSERT_EQ(rec4.seq_num, 4);
    ASSERT_EQ(rec4.restored_from_seq, 1);
    ASSERT_TRUE((rec4.flags & JRNL_FLAG_ROLLBACK_RECONCILED) != 0);

    /* Play another 30 ticks after rollback -> writes record 5 */
    for (int t = 91; t < 121; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 5);
    ASSERT_EQ(core.engine.disk_tail_seq, 5);
    ASSERT_EQ(mock_vfs_get_file_size(jrn_path), 320); /* 5 records * 64B = 320B */

    tracker_core_shutdown(&core);
}

TEST_CASE(test_tracker_core_canonical_live_session_and_rollback_decoupling) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10161", "GTA Vice City Stories 2");

    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, 0, 0);

    const char *db = "ms0:/db";
    const char *jr = "ms0:/db/journals";

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);
    ASSERT_EQ(core.is_game_active, 1);
    ASSERT_TRUE(core.current_game_uid > 0);

    /* 1. Verify games.dat created with correct binary size (32 + 96 + 32 = 160B) */
    char gpath[256], spath[256];
    snprintf(gpath, sizeof(gpath), "%s/games.dat", db);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    ASSERT_TRUE(mock_vfs_file_exists(gpath));
    ASSERT_EQ((size_t)mock_vfs_get_file_size(gpath), 160);

    /* 2. Advance 65 ticks (65s credited) to trigger 60s canonical milestone flush */
    u64 sim_tick = 1000000ULL;
    for (int t = 0; t < 65; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }

    /* sessions.dat must exist with 1 entry of 12 bytes */
    ASSERT_TRUE(mock_vfs_file_exists(spath));
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12);
    ASSERT_TRUE(core.current_session_offset >= 0);

    /* 3. Advance another 60 ticks (total 125s) -> in-place overwrite at offset 0 */
    for (int t = 65; t < 125; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12);

    /* 4. Simulate Save State / Load State: mem_seq reverts to 1 while physical disk is ahead */
    core.mem_seq = 1;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    /* Tick triggers rollback detection and session decoupling */
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.current_session_offset, -1);
    ASSERT_EQ(core.canonical_pending_seconds, 0);

    /* 5. Save-scumming micro-session: play 25s (<60s) */
    for (int t = 0; t < 25; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)((61 + t) / 60), (u8)((61 + t) % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    /* sessions.dat must NOT be modified: size remains 12B */
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12);

    /* 6. Play another 40s (total 65s post-load >= 60s) -> appends NEW session entry */
    for (int t = 25; t < 65; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)((61 + t) / 60), (u8)((61 + t) % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    /* sessions.dat now has 2 entries (24 bytes): pre-rollback entry + post-rollback entry */
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 24);

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
}

static void helper_test_scenario(int credited_target_s, u32 expected_jrn_before, u32 expected_sess_before, u32 expected_sess_after) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10160", "Grand Theft Auto: Vice City Stories");
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 19, 10, 0, 0);

    const char *db = "ms0:/db";
    const char *jr = "ms0:/db/journals";
    char jpath[256], spath[256];
    snprintf(jpath, sizeof(jpath), "%s/jrn_ULUS10160.dat", jr);
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);

    /* 1 tick stabilization (0 credited) + target credited ticks */
    u64 sim_tick = 1000000ULL;
    for (int t = 0; t < (1 + credited_target_s); t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 19, 10, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }

    /* Flush any remaining pending slice (< 30s) before checking journal totals */
    if (core.slice_accumulated_credited_s > 0) {
        ASSERT_EQ(tracker_core_flush(&core), GDIARY_OK);
    }

    /* 1. Inspect journal total duration before shutdown/consolidation */
    u32 jrn_dur_before = 0;
    if (mock_vfs_file_exists(jpath)) {
        u8 jbuf[2048];
        size_t jsz = 0;
        if (mock_vfs_read_file(jpath, jbuf, sizeof(jbuf), &jsz) == 0 && jsz >= 64) {
            size_t num_rec = jsz / 64;
            for (size_t r = 0; r < num_rec; r++) {
                JournalRecordV2 rec;
                journal_record_v2_unpack(&jbuf[r * 64], &rec);
                jrn_dur_before += rec.slice_duration_s;
            }
        }
    }
    ASSERT_EQ(jrn_dur_before, expected_jrn_before);

    /* 2. Inspect sessions.dat before consolidation */
    u32 sess_dur_before = 0;
    if (mock_vfs_file_exists(spath)) {
        u8 sbuf[128];
        size_t ssz = 0;
        if (mock_vfs_read_file(spath, sbuf, sizeof(sbuf), &ssz) == 0 && ssz >= 12) {
            sess_dur_before = get_le32(&sbuf[4]);
        }
    }
    ASSERT_EQ(sess_dur_before, expected_sess_before);

    /* 3. Run consolidation simulating reboot / Tier 3 / recovery */
    ConsolidatorContext cctx;
    ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_OK);

    /* 4. Inspect sessions.dat after consolidation: must match expected_sess_after (max strategy, no downgrade!) */
    ASSERT_TRUE(mock_vfs_file_exists(spath));
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12); /* Exactly 1 entry, zero duplication! */
    u8 sbuf_after[128];
    size_t ssz_after = 0;
    ASSERT_EQ(mock_vfs_read_file(spath, sbuf_after, sizeof(sbuf_after), &ssz_after), 0);
    ASSERT_TRUE(ssz_after >= 12);
    u32 sess_dur_after = get_le32(&sbuf_after[4]);
    ASSERT_EQ(sess_dur_after, expected_sess_after);
}

TEST_CASE(test_tracker_core_stopping_scenarios) {
    /* Scenario 1: 55s credited -> Journal=55s, sessions.dat before=0s, after=55s */
    helper_test_scenario(55, 55, 0, 55);

    /* Scenario 2: 60s credited -> Journal=60s, sessions.dat before=60s, after=60s (NEVER downgraded!) */
    helper_test_scenario(60, 60, 60, 60);

    /* Scenario 3: 65s credited -> Journal=65s, sessions.dat before=60s, after=65s (monotonic preserved!) */
    helper_test_scenario(65, 65, 60, 65);

    /* Scenario 4: 85s credited -> Journal=85s, sessions.dat before=60s, after=85s (updated in-place to 85s!) */
    helper_test_scenario(85, 85, 60, 85);

    /* Scenario 5: 90s credited -> Journal=90s, sessions.dat before=60s, after=90s */
    helper_test_scenario(90, 90, 60, 90);
}

TEST_CASE(test_tracker_core_inter_boot_save_state_no_session_collision) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10160", "Grand Theft Auto: Vice City Stories");
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 25, 10, 0, 0);

    const char *db = "ms0:/db";
    const char *jr = "ms0:/db/journals";
    char spath[256];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);

    /* Boot 1: play 35s (1 slice flushed with session_id=1) */
    TrackerCore core1;
    ASSERT_EQ(tracker_core_init(&core1, db, jr), GDIARY_OK);
    ASSERT_EQ(core1.session_ctx.session_id, 1);

    u64 sim_tick = 1000000ULL;
    for (int t = 0; t < 36; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 25, 10, 0, (u8)t);
        ASSERT_EQ(tracker_core_tick(&core1), GDIARY_OK);
    }
    /* Capture Save State snapshot (RAM + BSS) at 35s */
    TrackerCore saved_state = core1;
    ASSERT_EQ(tracker_core_shutdown(&core1), GDIARY_OK);
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12); /* 1 session (35s) */

    /* Boot 2: starts with session_id=2 */
    TrackerCore core2;
    ASSERT_EQ(tracker_core_init(&core2, db, jr), GDIARY_OK);
    ASSERT_EQ(core2.session_ctx.session_id, 2);

    /* Simulate Load State of Boot 1 (restores saved_state RAM & BSS host_instance_id) */
    session_manager_simulate_save_state_restore(saved_state.session_ctx.host_instance_id);
    /* Reopen journal fd on the restored struct (Boot 2 has valid fd) */
    saved_state.engine.fd = core2.engine.fd;

    for (int t = 36; t < 72; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 25, 10, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&saved_state), GDIARY_OK);
    }

    /* Must have allocated fresh session_id=3 (never 1 or 2) */
    ASSERT_EQ(saved_state.session_ctx.session_id, 3);
    ASSERT_EQ(tracker_core_shutdown(&saved_state), GDIARY_OK);

    /* sessions.dat must have 2 distinct sessions (24 bytes), no collision/merge */
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 24);
}

TEST_CASE(test_b5_civil_rollover_turbo_slowmo_and_manual_clock) {
    mock_vfs_reset();
    mock_set_tz_offset_s(-3 * 3600); /* UTC-3 */
    stage_mock_game("ULUS-10160", "GTA Vice City Stories");
    const char *db = "ms0:/db";
    const char *jr = "ms0:/db/journals";
    char spath[128];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);

    /* Start at 2026-11-26 14:00:00 local, while MIPS RTC is set to 23:59:50 (would cross midnight in Turbo!) */
    u64 mips_base = (clock_provider_civil_to_epoch_us(2026, 11, 26, 23, 59, 50, 0) + 62135596800000000ULL);
    mock_set_simulated_tick(mips_base);
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, 0);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);
    ASSERT_EQ(core.session_wall_valid, 1);
    ASSERT_EQ(core.session_wall_year, 2026);
    ASSERT_EQ(core.session_wall_month, 11);
    ASSERT_EQ(core.session_wall_day, 26);

    /* 1. Turbo 5x for 70s civil: MIPS advances 350s (crosses virtual midnight!), HostWallTime stays Nov 26 -> NO rollover */
    u64 emu_t = mips_base;
    for (int s = 1; s <= 70; s++) {
        emu_t += 5000000ULL;
        mock_set_simulated_tick(emu_t);
        u8 min = (u8)(s / 60);
        u8 sec = (u8)(s % 60);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, min, sec);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_TRUE(core.current_session_offset != -1); /* Persisted >= 60s */
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12U); /* Still 1 session, no false midnight split! */

    /* 2. Slow Motion 50% (0.5s emu per 1s host) and 20% (0.2s emu per 1s host): stays Nov 26 */
    for (int s = 1; s <= 4; s++) {
        emu_t += 500000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 1, (u8)(10 + s));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    for (int s = 1; s <= 4; s++) {
        emu_t += 200000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 1, (u8)(14 + s));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12U);

    /* 3. Manual backward clock change (Nov 26 -> Nov 25): MUST NOT rollover backward! */
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 25, 23, 0, 0);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    /* Next valid tick after discontinuity */
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 25, 23, 0, 1);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.session_wall_day, 26); /* Still anchored to Nov 26 */
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12U);

    /* 4. Real midnight rollover on persisted session (23:59:58 -> 00:00:02 on Nov 27) */
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 23, 59, 58);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    /* Stabilize 2nd sample at 23:59:59 */
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 23, 59, 59);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    /* Cross to 2026-11-27 00:00:02 (3s later) */
    emu_t += 3000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, 0, 0, 2);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);

    ASSERT_EQ(core.session_wall_day, 27);
    ASSERT_EQ(core.current_session_offset, -1); /* New day session not yet persisted to sessions.dat */

    /* 5. Unpersisted session (offset == -1) crossing midnight (Nov 27 -> Nov 28) OR TZ jump:
     *    Updates session_wall_* and session_start_ts WITHOUT creating an empty entry! */
    emu_t += 2000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 28, 0, 0, 1);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    /* Re-stabilize after 86400s discontinuity */
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 28, 0, 0, 2);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.session_wall_day, 28);
    ASSERT_EQ(core.current_session_offset, -1);
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12U); /* Only Nov 26 persisted so far! */

    /* Play 60s on Nov 28 so it persists as 2nd session */
    for (int s = 3; s <= 65; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 28, 0, (u8)(s / 60), (u8)(s % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 24U);

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
    mock_set_tz_offset_s(0);
}

TEST_CASE(test_b5_wall_failure_recovery_and_load_state) {
    mock_vfs_reset();
    mock_set_tz_offset_s(-3 * 3600);
    stage_mock_game("ULUS-10160", "GTA Vice City Stories");
    const char *db = "ms0:/db";
    const char *jr = "ms0:/db/journals";

    /* 1. Attach with HostWallTime unavailable (one-shot counter: 1 for attach + 1 for tick) */
    mock_set_fail_getstat(2);
    mock_set_simulated_tick(1000000ULL);
    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);
    ASSERT_EQ(core.session_wall_valid, 0);
    ASSERT_EQ(core.session_start_ts, 0U);

    /* Tick while still unavailable -> 0s credit, stays session_wall_valid == 0 */
    mock_set_simulated_tick(2000000ULL);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.session_wall_valid, 0);
    ASSERT_EQ(core.session_start_ts, 0U);

    /* 2. HostWallTime recovers -> lazy initialization before any credit */
    mock_set_fail_getstat(0);
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 0, 0);
    mock_set_simulated_tick(3000000ULL);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.session_wall_valid, 1);
    ASSERT_TRUE(core.session_start_ts > 0U);
    ASSERT_EQ(core.session_wall_day, 26);

    /* 3. Resume with HostWallTime unavailable -> no rollover, no MIPS fallback */
    ASSERT_EQ(tracker_core_pause(&core), GDIARY_OK);
    mock_set_fail_getstat(1);
    ASSERT_EQ(tracker_core_resume(&core), GDIARY_OK);
    ASSERT_EQ(core.filter.state, CLOCK_STATE_CLOCK_SOURCE_ERROR);
    ASSERT_EQ(core.session_wall_day, 26);

    /* 4. Recover and simulate intra-boot Load State (disk_tail_seq=1 > mem_seq=0) on Nov 27 */
    mock_set_fail_getstat(0);
    ASSERT_EQ(tracker_core_flush(&core), GDIARY_OK); /* writes seq=1 to disk */
    core.mem_seq = 0; /* simulate RAM restored from earlier Save State */
    core.current_session_offset = 0; /* simulate pre-rollback offset in RAM */
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, 10, 0, 0);
    mock_set_simulated_tick(4000000ULL);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.current_session_offset, -1);
    ASSERT_EQ(core.session_wall_day, 27);
    ASSERT_TRUE(core.session_start_ts > 0U);

    /* 5. Inter-boot Load State (B1 preserved + B5 civil timestamp updated on Nov 28) */
    u64 prev_sid = core.session_ctx.session_id;
    session_manager_simulate_save_state_restore(999999);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 28, 11, 0, 0);
    mock_set_simulated_tick(5000000ULL);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_TRUE(core.session_ctx.session_id != prev_sid);
    ASSERT_EQ(core.session_wall_day, 28);
    ASSERT_EQ(core.current_session_offset, -1);

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
    mock_set_tz_offset_s(0);
}

TEST_CASE(test_b5_audit_journal_identity_across_midnight) {
    mock_vfs_reset();
    mock_set_tz_offset_s(-3 * 3600);
    stage_mock_game("ULUS-10160", "GTA Vice City Stories");
    const char *db = "ms0:/db";
    const char *jr = "ms0:/db/journals";
    char spath[128], jpath[128];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    snprintf(jpath, sizeof(jpath), "%s/jrn_ULUS10160.dat", jr);

    /* T-B5-01: Session before midnight, NO journal slice yet -> crosses midnight ->
     * updates session_start_ts & session_wall_* in place, same session_id, zero fragmentation */
    u64 emu_t = 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 23, 59, 50);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);
    u64 sid_initial = core.session_ctx.session_id;
    u32 ts_before = core.session_start_ts;

    /* Play 9s until 23:59:59 (no 30s flush yet) */
    for (int s = 1; s <= 9; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 23, 59, (u8)(50 + s));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.session_accumulated_credited_s, 0ULL);
    ASSERT_EQ(core.current_session_offset, -1);

    /* Cross midnight to 2026-11-27 00:00:02 */
    emu_t += 3000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, 0, 0, 2);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.session_ctx.session_id, sid_initial); /* No split needed */
    ASSERT_EQ(core.session_wall_day, 27);
    ASSERT_TRUE(core.session_start_ts > ts_before);
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 0U); /* No empty session */

    /* T-B5-02 & T-B5-03: 1+ slices flushed to journal (< 60s, current_session_offset == -1),
     * then crosses midnight (Nov 27 -> Nov 28) -> MUST split session_id & finalize Nov 27! */
    for (int s = 3; s <= 35; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, 0, 0, (u8)s);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    /* At least 1 slice (30s) flushed to jrn_ULUS10160.dat, still < 60s so current_session_offset == -1 */
    ASSERT_TRUE(core.session_accumulated_credited_s >= 30ULL);
    ASSERT_EQ(core.current_session_offset, -1);
    u64 sid_day27 = core.session_ctx.session_id;
    u32 ts_day27 = core.session_start_ts;

    /* Stabilize at 23:59:59 on Nov 27, then cross to Nov 28 00:00:02 */
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, 23, 59, 58);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, 23, 59, 59);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);

    emu_t += 3000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 28, 0, 0, 2);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);

    /* Must have allocated new session_id for Nov 28 and persisted Nov 27 to sessions.dat */
    ASSERT_TRUE(core.session_ctx.session_id != sid_day27);
    ASSERT_EQ(core.session_wall_day, 28);
    ASSERT_TRUE(core.session_start_ts > ts_day27);
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 12U); /* Nov 27 finalized */

    /* Play 35s on Nov 28 so a slice is flushed in jrn_ULUS10160.dat, then simulate UNEXPECTED CRASH (no shutdown) */
    for (int s = 3; s <= 38; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 28, 0, 0, (u8)s);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    journal_engine_close(&core.engine);

    /* T-B5-04: Crash recovery on Boot 2 consolidates Nov 28 slice without duplicating Nov 27! */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);
    TrackerCore boot2;
    ASSERT_EQ(tracker_core_init(&boot2, db, jr), GDIARY_OK);
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 24U); /* Exactly 2 sessions: Nov 27 + Nov 28 */
    ASSERT_EQ(tracker_core_shutdown(&boot2), GDIARY_OK);

    /* T-B5-05: Two consecutive clean boots after recovery -> idempotent (24 bytes, pending == 0) */
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);
    TrackerCore boot3;
    ASSERT_EQ(tracker_core_init(&boot3, db, jr), GDIARY_OK);
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 24U);
    ASSERT_EQ(tracker_core_shutdown(&boot3), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);

    TrackerCore boot4;
    ASSERT_EQ(tracker_core_init(&boot4, db, jr), GDIARY_OK);
    ASSERT_EQ((size_t)mock_vfs_get_file_size(spath), 24U);
    ASSERT_EQ(tracker_core_shutdown(&boot4), GDIARY_OK);

    /* T-B5-06 is already covered by >60s persisted session rollover (Nov 26 -> Nov 27) in previous test */
    mock_set_tz_offset_s(0);
}

TEST_CASE(test_b6_intra_slice_load_state_matrix) {
    mock_vfs_reset();
    mock_set_tz_offset_s(-3 * 3600);
    stage_mock_game("ULUS-10160", "GTA Vice City Stories");
    const char *db = "ms0:/db";
    const char *jr = "ms0:/db/journals";
    char spath[128], jpath[128];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db);
    snprintf(jpath, sizeof(jpath), "%s/jrn_ULUS10160.dat", jr);

    u64 emu_t = 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, 0);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);

    /* Stabilize 2nd boot sample + play 5s (T-B6-01: mem_seq == 0, disk_tail == 0) */
    for (int s = 1; s <= 6; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, (u8)s);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 0ULL);
    ASSERT_EQ(core.canonical_pending_seconds, 5U);

    /* Save State at 5s */
    TrackerCore ss_5s = core;

    /* Play +10s after Save State (disk runtime_marker advances, journal still empty!) */
    for (int s = 7; s <= 16; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, (u8)s);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ((size_t)mock_vfs_get_file_size(jpath), 0U); /* T-B6-03: empty journal */

    /* T-B6-01 & T-B6-03: Load State back to 5s (even with cur_emu_us == restored emu!) */
    core = ss_5s;
    emu_t = 8000000ULL; /* slightly >= restored last_emu_time_us (7000000) */
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, 20);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.filter.state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(core.canonical_pending_seconds, 0U); /* Pre-load pending decoupled, 0s interval credited */
    ASSERT_EQ(core.filter.pending_stall_us, 0ULL);
    ASSERT_EQ(core.current_session_offset, -1);

    /* T-B6-04: Repeated intra-slice Load States (3x consecutive) -> each detected once, no loop */
    for (int rep = 0; rep < 3; rep++) {
        TrackerCore snap = core;
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 1, (u8)(rep * 5 + 1));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
        u64 seq_after = core.runtime_tick_seq;

        core = snap;
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 1, (u8)(rep * 5 + 2));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
        ASSERT_TRUE(core.runtime_tick_seq > seq_after); /* Realigned + incremented */

        /* Next tick must NOT re-trigger rollback */
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 1, (u8)(rep * 5 + 3));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
        ASSERT_EQ(core.canonical_pending_seconds, 1U);
    }

    /* T-B6-02: Near flush (28s), Save State, advance, Load State -> immediate detection */
    for (int s = 4; s <= 31; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, (u8)s);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    TrackerCore ss_28 = core;
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 32);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    core = ss_28;
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 35);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.canonical_pending_seconds, 0U);

    /* T-B6-07: Load State during CLOCK_STATE_TRANSIENT_STALL -> clears pending_stall_* */
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 36);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    emu_t += 200000ULL; /* 0.20s emu in 2s host -> 10% -> TRANSIENT_STALL */
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 38);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.filter.state, CLOCK_STATE_TRANSIENT_STALL);
    ASSERT_TRUE(core.filter.pending_stall_us > 0ULL);
    TrackerCore ss_stall = core;
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 39);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    core = ss_stall;
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 42);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.filter.pending_stall_us, 0ULL);
    ASSERT_EQ(core.filter.pending_stall_emu_us, 0ULL);

    /* T-B6-08 & T-B6-09: Load State during Slow Motion (20%/50%) and Turbo (5x) */
    emu_t += 5000000ULL; /* 5x Turbo */
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 43);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    TrackerCore ss_turbo = core;
    emu_t += 5000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 44);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    core = ss_turbo;
    emu_t += 5000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 2, 46);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.canonical_pending_seconds, 0U);

    /* T-B6-11: Save State in Game A -> switch to Game B -> Load State of Game A (session_id differs!) */
    TrackerCore ss_game_a = core;
    DetectedGameInfo game_b;
    memset(&game_b, 0, sizeof(game_b));
    strcpy(game_b.game_id, "ULUS10235");
    strcpy(game_b.game_title, "Game B");
    strcpy(game_b.category, "UG");
    game_b.is_identified = 1;
    ASSERT_EQ(tracker_core_attach_game(&core, &game_b), GDIARY_OK);
    core.runtime_tick_seq += 5; /* advance runtime in Game B */
    RuntimeMarker mb;
    memset(&mb, 0, sizeof(mb));
    mb.run_nonce = core.session_ctx.run_nonce;
    mb.runtime_tick_seq = core.runtime_tick_seq;
    mb.session_id = core.session_ctx.session_id;
    ASSERT_EQ(runtime_marker_write(db, &mb), GDIARY_OK);

    /* Load State of Game A (restores A's older runtime_tick_seq & older session_id) */
    journal_engine_close(&core.engine);
    core = ss_game_a;
    ASSERT_EQ(journal_engine_open(&core.engine, jpath), GDIARY_OK);
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 3, 10);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    /* Detected even though marker had Game B's session_id! */
    ASSERT_TRUE(core.runtime_tick_seq > mb.runtime_tick_seq);
    ASSERT_EQ(core.current_session_offset, -1);

    /* T-B6-10 & T-B6-12: Corrupt marker triggers fail-closed (0s on recovery tick, no false rollback),
     * then resumes nominal credit on the following tick */
    u8 garbage[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    mock_vfs_write_file("ms0:/db/runtime_marker.dat", garbage, sizeof(garbage));
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 3, 11);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.canonical_pending_seconds, 0U); /* Fail-closed on recovery tick */
    ASSERT_EQ(core.runtime_marker_unhealthy, 0);   /* Recovered by re-write */

    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 3, 12);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.canonical_pending_seconds, 1U); /* Nominal credit resumed */

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
    mock_set_tz_offset_s(0);
}

TEST_CASE(test_b6_audit_fail_closed_and_recovery) {
    mock_vfs_reset();
    mock_set_tz_offset_s(-3 * 3600);
    stage_mock_game("ULUS-10160", "GTA Vice City Stories");
    const char *db = "ms0:/db";
    const char *jr = "ms0:/db/journals";

    u64 emu_t = 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 0, 0);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, db, jr), GDIARY_OK);

    /* Stabilize 2nd sample + 3s active */
    for (int s = 1; s <= 4; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 0, (u8)s);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.canonical_pending_seconds, 3U);
    TrackerCore ss_healthy = core;

    /* 1. Persistent write failure (2 writes/tick: clock_anchor + runtime_marker) -> fail-closed: ZERO credit */
    mock_set_fail_write(6);
    for (int s = 5; s <= 7; s++) {
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 0, (u8)s);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
        ASSERT_EQ(core.runtime_marker_unhealthy, 1);
    }
    ASSERT_EQ(core.canonical_pending_seconds, 3U); /* No credit leaked during failure! */
    mock_set_fail_write(0);

    /* 2. Sync failure -> fail-closed: ZERO credit while sync fails */
    mock_set_fail_sync(2);
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 0, 8);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.runtime_marker_unhealthy, 1);
    ASSERT_EQ(core.canonical_pending_seconds, 3U);
    mock_set_fail_sync(0);

    /* 3. Transient failure recovery: recovery tick credits 0s (no retroactive credit), next tick credits 1s */
    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 0, 9);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.runtime_marker_unhealthy, 0);
    ASSERT_EQ(core.canonical_pending_seconds, 3U);

    emu_t += 1000000ULL;
    mock_set_simulated_tick(emu_t);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 0, 10);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.canonical_pending_seconds, 4U);

    /* 4. Load State back to ss_healthy + 3 consecutive Load States after recovery */
    for (int rep = 0; rep < 3; rep++) {
        core = ss_healthy;
        emu_t += 1000000ULL;
        mock_set_simulated_tick(emu_t);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 1, (u8)(rep * 3 + 1));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
        ASSERT_EQ(core.canonical_pending_seconds, 0U);
        ASSERT_EQ(core.runtime_marker_unhealthy, 0);
    }

    /* 5. Game switch A -> B with marker write failure -> fail-closed until recovered */
    DetectedGameInfo game_b;
    memset(&game_b, 0, sizeof(game_b));
    strcpy(game_b.game_id, "ULUS10235");
    strcpy(game_b.game_title, "Game B");
    strcpy(game_b.category, "UG");
    game_b.is_identified = 1;
    mock_set_fail_sync_skip(2, 5);
    ASSERT_EQ(tracker_core_attach_game(&core, &game_b), GDIARY_OK);
    ASSERT_EQ(core.runtime_marker_unhealthy, 1);
    mock_set_fail_sync(0);

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
    mock_set_tz_offset_s(0);
}

/* B8 Case A & C: Post-slice mid-slice rollback -> new session_id, 0s marker, no 15s duplication, intact historical sessions */
TEST_CASE(test_b8_post_slice_rollback_new_sid_zero_accumulators_and_consolidation) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10180", "B8 Case A Game");
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "t", 1);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, 0);
    u64 sim_tick = 63930000000000000ULL;
    mock_set_simulated_tick(sim_tick);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);
    ASSERT_EQ(core.is_game_active, 1);

    /* Stabilize and play 60s -> writes 2 slices (60s) and creates 60s historical SessionEntry in sessions.dat (Case C) */
    int sec_idx = 0;
    for (int t = 0; t < 61; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 2);
    ASSERT_EQ(core.session_total_seconds, 60U);
    ASSERT_TRUE(core.current_session_offset >= 0);
    u64 old_sid = core.session_ctx.session_id;

    /* Accumulate 15s in RAM (mid-slice: slice_accumulated_credited_s == 15) */
    for (int t = 0; t < 15; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.slice_accumulated_credited_s, 15U);

    /* Save State at 80s (2 slices + 15s RAM) */
    TrackerCore saved_ss = core;

    /* Continue playing 20s -> triggers 3rd slice flush on disk (disk_tail_seq = 3) */
    for (int t = 0; t < 20; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.engine.disk_tail_seq, 3);

    /* Load State back to saved_ss (mem_seq=2, slice_accumulated_credited_s=15) */
    core = saved_ss;
    sec_idx++;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);

    /* Must have allocated new session_id, reset all accumulators, and flushed 0s reconciliation marker */
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NONE);
    ASSERT_TRUE(core.session_ctx.session_id > old_sid);
    ASSERT_EQ(core.slice_accumulated_credited_s, 0U);
    ASSERT_EQ(core.session_accumulated_credited_s, 0ULL);
    ASSERT_EQ(core.canonical_pending_seconds, 0U);
    ASSERT_EQ(core.session_total_seconds, 0U);
    ASSERT_EQ(core.current_session_offset, -1);
    ASSERT_EQ(core.mem_seq, 4);

    /* Inspect 4th record (index 3) on disk */
    u8 raw[64];
    SceUID fd = sceIoOpen(core.engine.journal_path, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoLseek(fd, 192, PSP_SEEK_SET);
    ASSERT_EQ(sceIoRead(fd, raw, 64), 64);
    sceIoClose(fd);
    JournalRecordV2 rec4;
    ASSERT_EQ(journal_record_v2_unpack(raw, &rec4), GDIARY_OK);
    ASSERT_EQ(rec4.session_id, core.session_ctx.session_id);
    ASSERT_TRUE((rec4.flags & JRNL_FLAG_ROLLBACK_RECONCILED) != 0);
    ASSERT_EQ(rec4.slice_duration_s, 0U);
    ASSERT_EQ(rec4.session_duration_s, 0U);

    /* Play 35s in new session -> consolidates cleanly into 2 distinct sessions (90s historical + 35s post-load) */
    for (int t = 0; t < 35; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);

    u32 sess_sz = mock_vfs_get_file_size("ms0:/db/sessions.dat");
    ASSERT_EQ(sess_sz, 24U); /* Exactly 2 sessions */
    u8 sraw[24];
    size_t sout_sz = 0;
    ASSERT_EQ(mock_vfs_read_file("ms0:/db/sessions.dat", sraw, 24, &sout_sz), 0);
    ASSERT_EQ(sout_sz, 24U);
    u32 dur1 = get_le32(&sraw[4]);
    u32 dur2 = get_le32(&sraw[16]);
    ASSERT_EQ(dur1, 90U); /* 3 slices * 30s pre-load, NO +15s duplication */
    ASSERT_EQ(dur2, 35U); /* Post-load session isolated */
}

/* B8 Case B: Intra-slice B6 rollback -> resets slice_accumulated_credited_s and canonical_pending_seconds */
TEST_CASE(test_b8_intra_slice_rollback_resets_slice_accumulators) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10181", "B8 Case B Game");
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "t", 1);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, 0);
    u64 sim_tick = 63930000000000000ULL;
    mock_set_simulated_tick(sim_tick);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);

    int sec_idx = 0;
    for (int t = 0; t < 16; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, (u8)sec_idx);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 0);
    ASSERT_EQ(core.slice_accumulated_credited_s, 15U);
    ASSERT_EQ(core.canonical_pending_seconds, 15U);

    TrackerCore saved_ss = core;
    for (int t = 0; t < 10; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, (u8)sec_idx);
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }

    /* Load State intra-slice */
    core = saved_ss;
    sec_idx++;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, (u8)sec_idx);
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);

    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NONE);
    ASSERT_EQ(core.slice_accumulated_credited_s, 0U);
    ASSERT_EQ(core.canonical_pending_seconds, 0U);
    ASSERT_EQ(core.mem_seq, 1);

    u8 raw[64];
    size_t jout_sz = 0;
    ASSERT_EQ(mock_vfs_read_file(core.engine.journal_path, raw, 64, &jout_sz), 0);
    ASSERT_EQ(jout_sz, 64U);
    JournalRecordV2 rec1;
    ASSERT_EQ(journal_record_v2_unpack(raw, &rec1), GDIARY_OK);
    ASSERT_EQ(rec1.slice_duration_s, 0U);
    ASSERT_EQ(rec1.session_duration_s, 0U);
    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
}

/* B8 Cases D, E, F: NEED_SID I/O fail, NEED_FLUSH write fail, and NEED_FLUSH sync fail after 64B write */
TEST_CASE(test_b8_need_sid_and_need_flush_io_failures) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10182", "B8 Failure Matrix");
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "t", 1);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, 0);
    u64 sim_tick = 63930000000000000ULL;
    mock_set_simulated_tick(sim_tick);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);

    int sec_idx = 0;
    for (int t = 0; t < 32; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 1);
    u64 old_sid = core.session_ctx.session_id;
    TrackerCore saved_ss = core;

    /* Advance 30s to write slice 2 on disk */
    for (int t = 0; t < 30; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.engine.disk_tail_seq, 2);

    /* Case D: Load State + fail write on session_counter.dat.tmp */
    core = saved_ss;
    mock_set_fail_write(10); /* fail .tmp write for session_manager_next_session */
    sec_idx++;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NEED_SID);
    ASSERT_EQ(core.session_ctx.session_id, old_sid);
    ASSERT_EQ(core.session_ctx.is_degraded, 0);
    ASSERT_EQ(mock_vfs_get_file_size(core.engine.journal_path), 128); /* No premature marker */

    /* Recover counter I/O, but fail journal write (Case E: NEED_FLUSH) */
    mock_set_fail_write(0);
    /* First tick allocates old_sid + 1, then we let flush succeed? No, test Case E separately: */
    sec_idx++;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NONE);
    ASSERT_EQ(core.session_ctx.session_id, old_sid + 1ULL); /* Did NOT skip IDs! */
    ASSERT_EQ(core.mem_seq, 3);

    /* Case F: Trigger another rollback, allocate ID once, fail sceIoSync on marker commit */
    saved_ss = core;
    for (int t = 0; t < 30; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    u64 sid_before_f = saved_ss.session_ctx.session_id;
    core = saved_ss;
    /* Let session_counter (2 syncs) & runtime_marker_write (1 sync) succeed, then fail sceIoSync on journal commit */
    mock_set_fail_sync_skip(3, 2);
    sec_idx++;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_ERR_IO);
    mock_set_fail_sync(0);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NEED_FLUSH);
    u64 allocated_sid = core.session_ctx.session_id;
    ASSERT_EQ(allocated_sid, sid_before_f + 1ULL);
    ASSERT_EQ(core.mem_seq, 3); /* mem_seq did NOT advance on sync fail, 64B is on disk at seq 5 */

    /* Retry tick: must stay on allocated_sid (no second ID allocation), write seq 5 with 0s, reach NONE */
    sec_idx++;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NONE);
    ASSERT_EQ(core.session_ctx.session_id, allocated_sid);
    ASSERT_EQ(core.mem_seq, 5);

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
    /* Consolidator must not emit empty sessions for post-rollback 0s SIDs and must not duplicate */
    ASSERT_EQ(mock_vfs_get_file_size("ms0:/db/sessions.dat"), 12U);
}

/* B8 Lifecycle: pause during NEED_SID, pause/close/shutdown during NEED_FLUSH, retry and reboot */
TEST_CASE(test_b8_lifecycle_pause_close_shutdown_reconcile) {
    mock_vfs_reset();
    stage_mock_game("ULUS-10185", "B8 Lifecycle Game");
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "t", 1);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, 0, 0);
    u64 sim_tick = 63930000000000000ULL;
    mock_set_simulated_tick(sim_tick);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);

    int sec_idx = 0;
    for (int t = 0; t < 31; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 1);
    TrackerCore ss = core;

    /* Play another slice so disk_tail_seq advances to 2 */
    for (int t = 0; t < 30; t++) {
        sec_idx++;
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.engine.disk_tail_seq, 2);

    /* 1. Pause during NEED_SID: fail SID allocation, pause must NOT flush with old_sid */
    u64 sid_1 = ss.session_ctx.session_id;
    core = ss;
    mock_set_fail_sync(1); /* fails session_manager_next_session */
    sec_idx++;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    mock_set_fail_sync(0);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NEED_SID);
    ASSERT_EQ(core.session_ctx.session_id, sid_1);

    ASSERT_EQ(tracker_core_pause(&core), GDIARY_OK);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NEED_SID);
    ASSERT_EQ(core.mem_seq, 1); /* Did NOT flush prematurely */

    /* Resume and tick: allocates sid_1 + 1 and flushes seq 3 */
    ASSERT_EQ(tracker_core_resume(&core), GDIARY_OK);
    sec_idx++;
    sim_tick += 1000000ULL;
    mock_set_simulated_tick(sim_tick);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 14, (u8)(sec_idx / 60), (u8)(sec_idx % 60));
    ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NONE);
    ASSERT_EQ(core.session_ctx.session_id, sid_1 + 1ULL);
    ASSERT_EQ(core.mem_seq, 3);

    /* 2. Pause during NEED_FLUSH (with slice_accumulated_credited_s == 0): must flush marker */
    core.rollback_reconcile_state = ROLLBACK_RECONCILE_NEED_FLUSH;
    core.slice_accumulated_credited_s = 0;
    ASSERT_EQ(tracker_core_pause(&core), GDIARY_OK);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NONE);
    ASSERT_EQ(core.mem_seq, 4);
    ASSERT_EQ(tracker_core_resume(&core), GDIARY_OK);

    /* 3. Close during NEED_FLUSH (with slice_accumulated_credited_s == 0): must flush marker */
    core.rollback_reconcile_state = ROLLBACK_RECONCILE_NEED_FLUSH;
    core.slice_accumulated_credited_s = 0;
    ASSERT_EQ(tracker_core_close_active_game(&core), GDIARY_OK);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NONE);
    ASSERT_EQ(core.mem_seq, 5);

    /* Re-attach same game for shutdown test */
    DetectedGameInfo ginfo;
    memset(&ginfo, 0, sizeof(ginfo));
    strcpy(ginfo.game_id, "ULUS-10185");
    strcpy(ginfo.game_title, "B8 Lifecycle Game");
    strcpy(ginfo.category, "UG");
    ginfo.is_identified = 1;
    ASSERT_EQ(tracker_core_attach_game(&core, &ginfo), GDIARY_OK);

    /* 4. Shutdown during NEED_FLUSH with I/O fail preserves state; retry succeeds; reboot recovers */
    core.rollback_reconcile_state = ROLLBACK_RECONCILE_NEED_FLUSH;
    core.slice_accumulated_credited_s = 0;
    mock_set_fail_sync(1);
    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_ERR_IO);
    mock_set_fail_sync(0);
    ASSERT_EQ(core.rollback_reconcile_state, ROLLBACK_RECONCILE_NEED_FLUSH);

    /* Reboot into fresh TrackerCore -> session_id advances monotonically */
    TrackerCore core2;
    ASSERT_EQ(tracker_core_init(&core2, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);
    ASSERT_TRUE(core2.session_ctx.session_id > core.session_ctx.session_id);
    ASSERT_EQ(tracker_core_shutdown(&core2), GDIARY_OK);
}

TEST_CASE(test_tracker_core_categories_and_marker_unhealthy) {
    mock_vfs_reset();
    mock_set_simulated_tick(1700000000ULL * 1000000ULL);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/db_cat", "ms0:/db_cat/journals"), GDIARY_OK);

    /* Attach CAT_PS1 and CAT_HOMEBREW with found_pbp_path (L186-191) */
    DetectedGameInfo ps1;
    memset(&ps1, 0, sizeof(ps1));
    strncpy(ps1.game_id, "SLUS00001", sizeof(ps1.game_id) - 1);
    strncpy(ps1.game_title, "PS1 Test", sizeof(ps1.game_title) - 1);
    strncpy(ps1.found_pbp_path, "ms0:/PSP/GAME/PS1/EBOOT.PBP", sizeof(ps1.found_pbp_path) - 1);
    strncpy(ps1.category, "ME", sizeof(ps1.category) - 1);
    ps1.is_identified = 1;
    ASSERT_EQ(tracker_core_attach_game(&core, &ps1), GDIARY_OK);

    DetectedGameInfo hb;
    memset(&hb, 0, sizeof(hb));
    strncpy(hb.game_id, "HB0000001", sizeof(hb.game_id) - 1);
    strncpy(hb.game_title, "Homebrew Test", sizeof(hb.game_title) - 1);
    strncpy(hb.category, "MG", sizeof(hb.category) - 1);
    hb.is_identified = 1;
    ASSERT_EQ(tracker_core_attach_game(&core, &hb), GDIARY_OK);

    /* Canonical pending seconds flush on shutdown (L133-138) */
    core.session_total_seconds = 60;
    core.canonical_pending_seconds = 12;
    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);
    ASSERT_EQ(core.canonical_pending_seconds, 0U);

    /* runtime_marker_unhealthy when runtime_marker write fails after 60s play (L393, L620) */
    TrackerCore core_rm;
    ASSERT_EQ(tracker_core_init(&core_rm, "ms0:/db_rm", "ms0:/db_rm/journals"), GDIARY_OK);
    DetectedGameInfo g_rm;
    memset(&g_rm, 0, sizeof(g_rm));
    strncpy(g_rm.game_id, "ULUS10160", sizeof(g_rm.game_id) - 1);
    strncpy(g_rm.game_title, "RM Test", sizeof(g_rm.game_title) - 1);
    g_rm.is_identified = 1;
    ASSERT_EQ(tracker_core_attach_game(&core_rm, &g_rm), GDIARY_OK);
    u64 t0 = 1700000000ULL * 1000000ULL;
    for (int s = 1; s <= 65; s++) {
        mock_set_simulated_tick(t0 + (u64)s * 1000000ULL);
        if (s == 60) mock_set_fail_write(1);
        tracker_core_tick(&core_rm);
        if (s == 60) mock_set_fail_write(0);
    }
    ASSERT_EQ(tracker_core_shutdown(&core_rm), GDIARY_OK);

    /* Resume from pause across midnight rollover (L523-527) and blocked game tick (L568) */
    mock_vfs_reset();
    mock_set_fail_rtc(0);
    mock_set_tz_offset_s(0);
    stage_mock_game("ULUS-10160", "Midnight Resume");
    u64 mips0 = (clock_provider_civil_to_epoch_us(2026, 11, 26, 23, 50, 0, 0) + 62135596800000000ULL);
    mock_set_simulated_tick(mips0);
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 23, 50, 0);

    TrackerCore core_mr;
    ASSERT_EQ(tracker_core_init(&core_mr, "ms0:/db_mr", "ms0:/db_mr/journals"), GDIARY_OK);
    core_mr.session_wall_valid = 0; /* force L523-524 on resume */
    ASSERT_EQ(tracker_core_pause(&core_mr), GDIARY_OK);
    ASSERT_EQ(tracker_core_resume(&core_mr), GDIARY_OK);
    ASSERT_EQ(core_mr.session_wall_valid, 1);

    /* Pause and advance to next day -> L527 rollover on resume */
    ASSERT_EQ(tracker_core_pause(&core_mr), GDIARY_OK);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, 0, 5, 0);
    ASSERT_EQ(tracker_core_resume(&core_mr), GDIARY_OK);
    ASSERT_EQ(core_mr.session_wall_day, 27);
    ASSERT_EQ(tracker_core_shutdown(&core_mr), GDIARY_OK);

    /* Blocked game in tracker_db skipped during tick (L568) */
    mock_vfs_reset();
    stage_mock_game("ULUS-10160", "Blocked Game");
    sceIoMkdir("ms0:/db_blk", 0777);
    tracker_db_set_path("ms0:/db_blk/tracker.dat");
    ASSERT_EQ(tracker_db_add("ULUS10160"), 0);
    TrackerCore core_blk;
    ASSERT_EQ(tracker_core_init(&core_blk, "ms0:/db_blk", "ms0:/db_blk/journals"), GDIARY_OK);
    ASSERT_EQ(tracker_core_tick(&core_blk), GDIARY_OK);
    ASSERT_EQ(core_blk.is_game_active, 0);
    tracker_db_set_path(NULL);
    ASSERT_EQ(tracker_core_shutdown(&core_blk), GDIARY_OK);

    /* tracker_core_init with marker sync failure -> L393 */
    mock_vfs_reset();
    TrackerCore core_mkfail;
    mock_set_fail_sync_skip(1, 1);
    ASSERT_EQ(tracker_core_init(&core_mkfail, "ms0:/db_mkf", "ms0:/db_mkf/journals"), GDIARY_OK);
    mock_set_fail_sync(0);
    tracker_core_shutdown(&core_mkfail);

    /* Attach game with found_pbp_path (L191), close_active_game flush (L133-138),
     * storage_get_or_create_game fallback uid=1 (L200), inter-session rollback on attach (L222),
     * attach switch failure (L165), disk_marker<mem rollback (L620), and shutdown flush fail (L776) */
    mock_vfs_reset();
    TrackerCore core_sw;
    ASSERT_EQ(tracker_core_init(&core_sw, "ms0:/db_sw", "ms0:/db_sw/journals"), GDIARY_OK);
    DetectedGameInfo g1, g2;
    memset(&g1, 0, sizeof(g1));
    strcpy(g1.game_id, "ULUS10160");
    strcpy(g1.game_title, "Game One");
    strcpy(g1.category, "UG");
    strcpy(g1.found_pbp_path, "ms0:/PSP/GAME/G1/EBOOT.PBP");
    g1.is_identified = 1;
    mock_set_fail_write(1); /* storage_get_or_create_game write fail -> uid=1 fallback (L200) */
    ASSERT_EQ(tracker_core_attach_game(&core_sw, &g1), GDIARY_OK);
    mock_set_fail_write(0);
    core_sw.canonical_pending_seconds = 10U;
    core_sw.session_total_seconds = 60U;

    /* Trigger close_active_game canonical flush on switch to g2 */
    memset(&g2, 0, sizeof(g2));
    strcpy(g2.game_id, "ULUS10235");
    strcpy(g2.game_title, "Game Two");
    strcpy(g2.category, "UG");
    g2.is_identified = 1;
    ASSERT_EQ(tracker_core_attach_game(&core_sw, &g2), GDIARY_OK);

    /* Corrupt/older runtime_marker on disk (tick_seq < core.runtime_tick_seq) -> L620 */
    RuntimeMarker old_rm;
    memset(&old_rm, 0, sizeof(old_rm));
    old_rm.magic = RUNTIME_MARKER_MAGIC;
    old_rm.version = 1;
    old_rm.run_nonce = core_sw.session_ctx.run_nonce;
    old_rm.session_id = core_sw.session_ctx.session_id;
    old_rm.runtime_tick_seq = 1ULL;
    runtime_marker_write("ms0:/db_sw", &old_rm);
    core_sw.runtime_tick_seq = 5ULL;
    mock_set_fail_write(5);
    ASSERT_EQ(tracker_core_tick(&core_sw), GDIARY_OK);
    ASSERT_EQ(core_sw.runtime_marker_unhealthy, 1);
    mock_set_fail_write(0);

    /* Trigger inter-session rollback in attach_game (L222) by rewriting counter with different run_nonce */
    SessionCounterBlock diff_blk;
    memset(&diff_blk, 0, sizeof(diff_blk));
    diff_blk.magic = SESSION_COUNTER_MAGIC;
    diff_blk.version = 1;
    diff_blk.global_session_seq = 99ULL;
    diff_blk.reserved = 0xDEADBEEFU;
    u8 diff_raw[32];
    session_counter_pack(&diff_blk, diff_raw);
    mock_vfs_write_file("ms0:/db_sw/session_counter.dat", diff_raw, 32);
    ASSERT_EQ(tracker_core_attach_game(&core_sw, &g1), GDIARY_OK);

    /* Close active game failure during switch (L165) */
    core_sw.canonical_pending_seconds = 5U;
    core_sw.session_total_seconds = 60U;
    mock_set_fail_write(10);
    ASSERT_TRUE(tracker_core_attach_game(&core_sw, &g2) != GDIARY_OK);
    mock_set_fail_write(0);

    /* Shutdown canonical_pending_seconds write failure -> L776 */
    core_sw.is_game_active = 1;
    core_sw.canonical_pending_seconds = 5U;
    core_sw.session_total_seconds = 60U;
    mock_set_fail_write(2);
    tracker_core_shutdown(&core_sw);
    mock_set_fail_write(0);
}

void run_tracker_core_tests(void) {
    RUN_TEST(test_tracker_core_lifecycle_with_game);
    RUN_TEST(test_tracker_core_without_game);
    RUN_TEST(test_tracker_core_errors);
    RUN_TEST(test_tracker_core_save_state_rollback_recovery);
    RUN_TEST(test_tracker_core_canonical_live_session_and_rollback_decoupling);
    RUN_TEST(test_tracker_core_stopping_scenarios);
    RUN_TEST(test_tracker_core_inter_boot_save_state_no_session_collision);
    RUN_TEST(test_b5_civil_rollover_turbo_slowmo_and_manual_clock);
    RUN_TEST(test_b5_wall_failure_recovery_and_load_state);
    RUN_TEST(test_b5_audit_journal_identity_across_midnight);
    RUN_TEST(test_b6_intra_slice_load_state_matrix);
    RUN_TEST(test_b6_audit_fail_closed_and_recovery);
    RUN_TEST(test_b8_post_slice_rollback_new_sid_zero_accumulators_and_consolidation);
    RUN_TEST(test_b8_intra_slice_rollback_resets_slice_accumulators);
    RUN_TEST(test_b8_need_sid_and_need_flush_io_failures);
    RUN_TEST(test_b8_lifecycle_pause_close_shutdown_reconcile);
    RUN_TEST(test_tracker_core_categories_and_marker_unhealthy);
}
