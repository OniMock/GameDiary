/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Tracker Core Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "tracker_core.h"
#include "mock_pspkernel.h"
#include "journal_serialization.h"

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

    /* Run 30 ticks -> writes record 1 (seq 1) */
    u64 sim_tick = 1000000ULL;
    for (int t = 0; t < 30; t++) {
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
    for (int t = 30; t < 60; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(t / 60), (u8)(t % 60));
        ASSERT_EQ(tracker_core_tick(&core), GDIARY_OK);
    }
    ASSERT_EQ(core.mem_seq, 2);
    ASSERT_EQ(core.engine.disk_tail_seq, 2);

    /* Player plays another 30 ticks -> writes record 3 (seq 3) */
    for (int t = 60; t < 90; t++) {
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
    for (int t = 90; t < 120; t++) {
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

void run_tracker_core_tests(void) {
    RUN_TEST(test_tracker_core_lifecycle_with_game);
    RUN_TEST(test_tracker_core_without_game);
    RUN_TEST(test_tracker_core_errors);
    RUN_TEST(test_tracker_core_save_state_rollback_recovery);
}
