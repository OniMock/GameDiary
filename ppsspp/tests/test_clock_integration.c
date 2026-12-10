/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Deterministic Clock Integration Tests (T-11-E/F)
 *
 *  Exercises the real production path:
 *    clock_filter_should_probe() -> tracker_core_tick() ->
 *    clock_provider_probe_wall_time() / clock_provider_get_emu_time() ->
 *    clock_filter_process_tick() -> JournalEngine / sessions.dat
 *
 *  Controlled via clock_provider_set_mock_backend() and mock_pspkernel.
 *  Reproduces main.c's probe scheduling loop without running main.c's
 *  PSP kernel thread or real PPSSPP emulation.
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "tracker_core.h"
#include "clock_provider.h"
#include "clock_filter.h"
#include "real_clock.h"
#include "journal_serialization.h"
#include "mock_pspkernel.h"
#include "common/models.h"
#include "common/db_schema.h"

/* Controlled deterministic clock state */
static u64 s_host_us = 0;
static u64 s_emu_us  = 0;

static void sync_mock_kernel_clocks(u64 host_us, u64 emu_us) {
    u64 sec = host_us / 1000000ULL;
    u32 day_sec = (u32)(sec % 86400ULL);
    u8 hour = (u8)(day_sec / 3600U);
    u8 min  = (u8)((day_sec % 3600U) / 60U);
    u8 s    = (u8)(day_sec % 60U);
    mock_set_simulated_tick(emu_us);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, hour, min, s);
}

static int integ_mock_wall_fn(const char *anchor, HostWallTime *out_time) {
    (void)anchor;
    if (!out_time) return GDIARY_ERR_INVALID_ARG;
    u64 sec = s_host_us / 1000000ULL;
    u32 day_sec = (u32)(sec % 86400ULL);
    out_time->year        = 2026;
    out_time->month       = 11;
    out_time->day         = 27;
    out_time->hour        = (u8)(day_sec / 3600U);
    out_time->minute      = (u8)((day_sec % 3600U) / 60U);
    out_time->second      = (u8)(day_sec % 60U);
    out_time->microsecond = (u32)(s_host_us % 1000000ULL);
    out_time->epoch_sec   = sec;
    out_time->is_valid    = 1;
    return GDIARY_OK;
}

static int integ_mock_emu_fn(VirtualEmuTime *out_time) {
    if (!out_time) return GDIARY_ERR_INVALID_ARG;
    out_time->emu_time_us = s_emu_us;
    return GDIARY_OK;
}

static void stage_integ_game(const char *disc_id, const char *title) {
    u8 buf[512];
    memset(buf, 0, sizeof(buf));
    buf[0] = 0x00; buf[1] = 'P'; buf[2] = 'S'; buf[3] = 'F';
    put_le32(&buf[4], 0x00000101);
    put_le32(&buf[8], 52);
    put_le32(&buf[12], 80);
    put_le32(&buf[16], 2);
    memcpy(&buf[52], "DISC_ID\0TITLE\0", 14);

    size_t id_len = strlen(disc_id) + 1;
    size_t title_len = strlen(title) + 1;
    memcpy(&buf[80], disc_id, id_len);
    memcpy(&buf[80 + 16], title, title_len);

    put_le16(&buf[20], 0);
    put_le16(&buf[22], 0x0204);
    put_le32(&buf[24], (u32)id_len);
    put_le32(&buf[28], 16);
    put_le32(&buf[32], 0);

    put_le16(&buf[36], 8);
    put_le16(&buf[38], 0x0204);
    put_le32(&buf[40], (u32)title_len);
    put_le32(&buf[44], 64);
    put_le32(&buf[48], 16);

    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", buf, 150);
}

typedef struct {
    u64 last_probe_emu_us;
    u64 last_flip_emu_us;
    u64 last_seen_host_epoch;
    u32 now_ms;
    u32 last_tick_time_ms;
} ProbeLoopState;

typedef struct {
    u32 probes;
    u32 state_counts[16];
    ClockFilterState first_state;
    ClockFilterState last_state;
    int saw_transient_stall;
    int saw_active_nominal;
    int saw_emu_paused_after_active;
    u64 total_host_us;
    u64 total_emu_us;
    u32 ram_credited_before_phase;
    u32 ram_credited_after_phase;
} PhaseReport;

static u32 ram_credited_total(const TrackerCore *core) {
    return (u32)core->session_accumulated_credited_s + core->slice_accumulated_credited_s;
}

/*
 * Replicates main.c's probe scheduling loop (lines 698-751) in deterministic
 * 10ms civil steps without running main.c's PSP kernel thread.
 */
static void run_controlled_phase(TrackerCore *core,
                                 ProbeLoopState *loop,
                                 double speed_ratio,
                                 u32 duration_host_ms,
                                 int check_no_pause_after_nominal,
                                 PhaseReport *rep) {
    memset(rep, 0, sizeof(*rep));
    rep->ram_credited_before_phase = ram_credited_total(core);

    const u32 step_ms = 10U;
    const u64 step_host_us = 10000ULL;
    const u64 step_emu_us  = (u64)(10000.0 * speed_ratio + 0.5);
    u32 steps = duration_host_ms / step_ms;
    int nominal_established = 0;

    for (u32 i = 0; i < steps; i++) {
        s_host_us += step_host_us;
        s_emu_us  += step_emu_us;
        loop->now_ms += step_ms;
        rep->total_host_us += step_host_us;
        rep->total_emu_us  += step_emu_us;

        u64 emu_since_probe = s_emu_us - loop->last_probe_emu_us;
        u64 emu_since_flip  = s_emu_us - loop->last_flip_emu_us;
        u32 wall_since_probe_ms = loop->now_ms - loop->last_tick_time_ms;

        if (clock_filter_should_probe(&core->filter, emu_since_probe, emu_since_flip, wall_since_probe_ms)) {
            loop->last_probe_emu_us = s_emu_us;
            loop->last_tick_time_ms = loop->now_ms;
            sync_mock_kernel_clocks(s_host_us, s_emu_us);

            ASSERT_EQ(tracker_core_tick(core), GDIARY_OK);
            rep->probes++;

            ClockFilterState st = core->filter.state;
            if ((int)st >= 0 && (int)st < 16) {
                rep->state_counts[(int)st]++;
            }
            if (rep->probes == 1) {
                rep->first_state = st;
            }
            rep->last_state = st;

            if (st == CLOCK_STATE_TRANSIENT_STALL) {
                rep->saw_transient_stall = 1;
            }
            if (st == CLOCK_STATE_ACTIVE_NOMINAL) {
                rep->saw_active_nominal = 1;
                nominal_established = 1;
            }
            if (check_no_pause_after_nominal && nominal_established && st == CLOCK_STATE_EMU_PAUSED) {
                rep->saw_emu_paused_after_active = 1;
            }

            if (core->filter.last_host_epoch != loop->last_seen_host_epoch) {
                loop->last_seen_host_epoch = core->filter.last_host_epoch;
                loop->last_flip_emu_us = s_emu_us;
            }
        }
    }
    rep->ram_credited_after_phase = ram_credited_total(core);
}

static void init_integ_session(TrackerCore *core, ProbeLoopState *loop) {
    mock_vfs_reset();
    stage_integ_game("ULUS-10160", "GTA Vice City Stories");

    s_host_us = clock_provider_civil_to_epoch_us(2026, 11, 27, 20, 0, 0, 0);
    s_emu_us  = 1000000ULL;
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    sync_mock_kernel_clocks(s_host_us, s_emu_us);
    clock_provider_set_mock_backend(integ_mock_wall_fn, integ_mock_emu_fn);

    ASSERT_EQ(tracker_core_init(core, "ms0:/db", "ms0:/db/journals"), GDIARY_OK);
    ASSERT_EQ(core->is_game_active, 1);

    memset(loop, 0, sizeof(*loop));
    loop->last_probe_emu_us = s_emu_us;
    loop->last_flip_emu_us  = s_emu_us;
    loop->last_seen_host_epoch = core->filter.last_host_epoch;

    /* Stabilize 2 boot samples at 100% (1000ms aligned to second boundary) so filter enters ACTIVE_NOMINAL */
    PhaseReport boot_rep;
    run_controlled_phase(core, loop, 1.0, 1000U, 0, &boot_rep);
    ASSERT_EQ(core->filter.is_initialized, 1);
    ASSERT_EQ(core->filter.state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(ram_credited_total(core), 0U);
}

static void inspect_persisted_journal(const char *path, u32 *out_records, u32 *out_total_dur_s) {
    *out_records = 0;
    *out_total_dur_s = 0;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return;

    u8 rec_buf[64];
    u64 prev_seq = 0;
    while (sceIoRead(fd, rec_buf, 64) == 64) {
        JournalRecordV2 rec;
        if (journal_record_v2_unpack(rec_buf, &rec) == GDIARY_OK) {
            ASSERT_TRUE(rec.seq_num > prev_seq);
            prev_seq = rec.seq_num;
            (*out_records)++;
            *out_total_dur_s += rec.slice_duration_s;
        }
    }
    sceIoClose(fd);
}

static void inspect_persisted_sessions(const char *path, u32 *out_entries, u32 *out_total_dur_s) {
    *out_entries = 0;
    *out_total_dur_s = 0;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return;

    SessionEntry entry;
    while (sceIoRead(fd, &entry, sizeof(entry)) == (int)sizeof(entry)) {
        (*out_entries)++;
        *out_total_dur_s += entry.duration;
    }
    sceIoClose(fd);
}

static void run_t11e_variant(double slow_ratio, u32 slow_ms, const char *label) {
    TrackerCore core;
    ProbeLoopState loop;
    init_integ_session(&core, &loop);

    PhaseReport base_rep, slow_rep;
    run_controlled_phase(&core, &loop, 1.0, 15000U, 1, &base_rep);
    u32 base_credited = ram_credited_total(&core);
    ASSERT_EQ(base_credited, 15U);

    run_controlled_phase(&core, &loop, slow_ratio, slow_ms, 0, &slow_rep);

    /* Zero additional credit during < 4% phase */
    ASSERT_EQ(slow_rep.ram_credited_after_phase, base_credited);
    ASSERT_EQ(core.session_accumulated_credited_s, 0U);
    ASSERT_EQ(core.slice_accumulated_credited_s, 15U);
    ASSERT_EQ(core.canonical_pending_seconds, 15U);
    ASSERT_EQ(core.session_total_seconds, 0U);
    ASSERT_EQ(core.filter.pending_stall_us, 0ULL);
    ASSERT_TRUE(core.filter.ema_speed_ratio >= CLOCK_FILTER_MIN_ELIGIBLE_RATIO);
    ASSERT_TRUE(slow_rep.probes > 0U);
    ASSERT_EQ(slow_rep.state_counts[CLOCK_STATE_ACTIVE_NOMINAL], 0U);
    ASSERT_EQ(slow_rep.state_counts[CLOCK_STATE_TRANSIENT_STALL], 0U);
    ASSERT_TRUE(slow_rep.state_counts[CLOCK_STATE_EMU_PAUSED] == slow_rep.probes);

    /* Persistence before shutdown: no slice flushed yet (< 30s), no session (< 60s) */
    u32 jrn_recs_pre = 0, jrn_dur_pre = 0, sess_cnt_pre = 0, sess_dur_pre = 0;
    inspect_persisted_journal("ms0:/db/journals/jrn_ULUS10160.dat", &jrn_recs_pre, &jrn_dur_pre);
    inspect_persisted_sessions("ms0:/db/sessions.dat", &sess_cnt_pre, &sess_dur_pre);
    ASSERT_EQ(jrn_recs_pre, 0U);
    ASSERT_EQ(sess_cnt_pre, 0U);

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);

    /* Persistence after shutdown: only the 15s baseline is in journal and sessions.dat; 0s from < 4% */
    u32 jrn_recs_post = 0, jrn_dur_post = 0, sess_cnt_post = 0, sess_dur_post = 0;
    inspect_persisted_journal("ms0:/db/journals/jrn_ULUS10160.dat", &jrn_recs_post, &jrn_dur_post);
    inspect_persisted_sessions("ms0:/db/sessions.dat", &sess_cnt_post, &sess_dur_post);
    ASSERT_EQ(jrn_recs_post, 1U);
    ASSERT_EQ(jrn_dur_post, 15U);
    ASSERT_EQ(sess_cnt_post, 1U);
    ASSERT_EQ(sess_dur_post, 15U);

    printf("    [T-11-E %s] probes=%u base=%us after_slow=%us jrn_post=%u(%us) ema=%.4f\n",
           label, slow_rep.probes, base_credited, slow_rep.ram_credited_after_phase,
           jrn_recs_post, jrn_dur_post, core.filter.ema_speed_ratio);

    clock_provider_reset_backend();
}

TEST_CASE(test_integ_t11e_below_4pct_1pct) {
    run_t11e_variant(0.01, 90000U, "1pct");
}

TEST_CASE(test_integ_t11e_below_4pct_2pct) {
    run_t11e_variant(0.02, 90000U, "2pct");
}

TEST_CASE(test_integ_t11e_below_4pct_3pct) {
    run_t11e_variant(0.03, 90000U, "3pct");
}

TEST_CASE(test_integ_t11f_3pct_to_5pct) {
    TrackerCore core;
    ProbeLoopState loop;
    init_integ_session(&core, &loop);

    PhaseReport base_rep, r3_rep, r5_rep;
    /* 1. Baseline 15s @ 100% */
    run_controlled_phase(&core, &loop, 1.0, 15000U, 1, &base_rep);
    ASSERT_EQ(ram_credited_total(&core), 15U);

    /* 2. 60s @ 3% (< 4% floor) */
    run_controlled_phase(&core, &loop, 0.03, 60000U, 0, &r3_rep);
    ASSERT_EQ(r3_rep.ram_credited_after_phase, 15U);
    ASSERT_EQ(r3_rep.state_counts[CLOCK_STATE_EMU_PAUSED], r3_rep.probes);
    ASSERT_EQ(core.filter.pending_stall_us, 0ULL);

    /* 3. Transition to 90s @ 5% */
    run_controlled_phase(&core, &loop, 0.05, 90000U, 1, &r5_rep);

    /* Hysteresis: mixed boundary probe may still be < 4% (EMU_PAUSED), then 5% enters TRANSIENT_STALL -> ACTIVE_NOMINAL with no persistent EMU_PAUSED */
    ASSERT_TRUE(r5_rep.first_state == CLOCK_STATE_EMU_PAUSED || r5_rep.first_state == CLOCK_STATE_TRANSIENT_STALL);
    ASSERT_TRUE(r5_rep.state_counts[CLOCK_STATE_EMU_PAUSED] <= 1U);
    ASSERT_TRUE(r5_rep.saw_transient_stall);
    ASSERT_TRUE(r5_rep.saw_active_nominal);
    ASSERT_EQ(r5_rep.saw_emu_paused_after_active, 0);

    /* No retroactive credit from the 60s @ 3%, and full 90s @ 5% credited (15 + 90 = 105s, <=1s rem/stall) */
    u32 ram_total = ram_credited_total(&core);
    ASSERT_TRUE(ram_total >= 104U && ram_total <= 105U);
    ASSERT_TRUE(core.filter.pending_stall_us <= 400000ULL);

    /* Persistence before shutdown: >= 3 slices flushed (90s), >= 1 canonical session update (>= 60s) */
    u32 jrn_recs_pre = 0, jrn_dur_pre = 0, sess_cnt_pre = 0, sess_dur_pre = 0;
    inspect_persisted_journal("ms0:/db/journals/jrn_ULUS10160.dat", &jrn_recs_pre, &jrn_dur_pre);
    inspect_persisted_sessions("ms0:/db/sessions.dat", &sess_cnt_pre, &sess_dur_pre);
    ASSERT_TRUE(jrn_recs_pre >= 3U);
    ASSERT_EQ(sess_cnt_pre, 1U);
    ASSERT_TRUE(sess_dur_pre >= 60U && sess_dur_pre <= 105U);

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);

    /* Persistence after shutdown: full 104..105s persisted without duplication */
    u32 jrn_recs_post = 0, jrn_dur_post = 0, sess_cnt_post = 0, sess_dur_post = 0;
    inspect_persisted_journal("ms0:/db/journals/jrn_ULUS10160.dat", &jrn_recs_post, &jrn_dur_post);
    inspect_persisted_sessions("ms0:/db/sessions.dat", &sess_cnt_post, &sess_dur_post);
    ASSERT_EQ(jrn_dur_post, ram_total);
    ASSERT_EQ(sess_cnt_post, 1U);
    ASSERT_EQ(sess_dur_post, ram_total);

    printf("    [T-11-F 3pct->5pct] probes_3=%u probes_5=%u ram=%us jrn_pre=%u(%us) jrn_post=%u(%us) sess_post=%u(%us)\n",
           r3_rep.probes, r5_rep.probes, ram_total, jrn_recs_pre, jrn_dur_pre,
           jrn_recs_post, jrn_dur_post, sess_cnt_post, sess_dur_post);

    clock_provider_reset_backend();
}

TEST_CASE(test_integ_regression_3pct_5pct_3pct) {
    TrackerCore core;
    ProbeLoopState loop;
    init_integ_session(&core, &loop);

    PhaseReport base_rep, r3a_rep, r5_rep, r3b_rep;
    run_controlled_phase(&core, &loop, 1.0, 15000U, 1, &base_rep);
    ASSERT_EQ(ram_credited_total(&core), 15U);

    run_controlled_phase(&core, &loop, 0.03, 45000U, 0, &r3a_rep);
    ASSERT_EQ(r3a_rep.ram_credited_after_phase, 15U);

    run_controlled_phase(&core, &loop, 0.05, 60000U, 1, &r5_rep);
    u32 after_5pct = ram_credited_total(&core);
    ASSERT_TRUE(after_5pct >= 74U && after_5pct <= 75U);
    u64 rem_before_drop = core.filter.credit_remainder_us;

    run_controlled_phase(&core, &loop, 0.03, 45000U, 0, &r3b_rep);
    ASSERT_EQ(ram_credited_total(&core), after_5pct);
    ASSERT_EQ(r3b_rep.state_counts[CLOCK_STATE_EMU_PAUSED], r3b_rep.probes);
    ASSERT_EQ(core.filter.pending_stall_us, 0ULL);
    ASSERT_EQ(core.filter.credit_remainder_us, rem_before_drop);

    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_OK);

    u32 jrn_recs_post = 0, jrn_dur_post = 0, sess_cnt_post = 0, sess_dur_post = 0;
    inspect_persisted_journal("ms0:/db/journals/jrn_ULUS10160.dat", &jrn_recs_post, &jrn_dur_post);
    inspect_persisted_sessions("ms0:/db/sessions.dat", &sess_cnt_post, &sess_dur_post);
    ASSERT_EQ(jrn_dur_post, after_5pct);
    ASSERT_EQ(sess_cnt_post, 1U);
    ASSERT_EQ(sess_dur_post, after_5pct);

    printf("    [Regression 3->5->3] after_5pct=%us after_3pct_drop=%us sess_post=%u(%us) rem_us=%llu\n",
           after_5pct, ram_credited_total(&core), sess_cnt_post, sess_dur_post,
           (unsigned long long)core.filter.credit_remainder_us);

    clock_provider_reset_backend();
}

TEST_CASE(test_integ_real_clock_below_5pct_limitation) {
    /*
     * Documents real_clock_update() behavior below 5%:
     * real_clock.c defines REAL_CLOCK_MIN_SPEED = 0.05, so between wall-clock
     * calibrations its UI estimator advances now_ms at 5% speed (d_emu / 0.05),
     * whereas HostWallTime and emu_time_us delivered to ClockFilter remain at 3%.
     */
    mock_vfs_reset();
    s_host_us = clock_provider_civil_to_epoch_us(2026, 11, 27, 20, 0, 0, 0);
    s_emu_us  = 1000000ULL;
    clock_provider_set_mock_backend(integ_mock_wall_fn, integ_mock_emu_fn);

    RealClockContext rc;
    real_clock_init(&rc);
    real_clock_update(&rc, 1, NULL);

    /* Calibrate at 3% (8.333s civil < 10s suspend threshold, 250ms emu >= 200ms & >= 250ms est_real) */
    for (int c = 0; c < 4; c++) {
        s_host_us += 8333333ULL;
        s_emu_us  += 250000ULL;
        real_clock_update(&rc, 1, NULL);
    }
    u32 t0_ms = real_clock_update(&rc, 0, NULL);

    /* Next 1000ms civil at 3% (30,000 us emu): estimator is clamped at ~0.05 (not 0.03) */
    s_host_us += 1000000ULL;
    s_emu_us  += 30000ULL;
    u32 t1_ms = real_clock_update(&rc, 0, NULL);
    u32 est_delta_ms = t1_ms - t0_ms;

    ASSERT_TRUE(rc.speed_ratio >= 0.05 && rc.speed_ratio <= 0.052);
    ASSERT_TRUE(est_delta_ms >= 580U && est_delta_ms <= 610U);

    clock_provider_reset_backend();
}

TEST_CASE(test_integ_strategy_a_close_failure_fallback_and_recovery) {
    mock_vfs_reset();
    clock_provider_reset_backend();
    clock_provider_init("ms0:/PSP/SYSTEM/ppsspp_clock.tmp");

    u64 emu_us = 1000000ULL;
    mock_set_simulated_tick(emu_us);

    RealClockContext rc;
    real_clock_init(&rc);
    u32 init_ms = real_clock_update(&rc, 0, NULL);
    ASSERT_EQ(init_ms, 0U);
    ASSERT_EQ(rc.subsecond_capable, 0);
    ASSERT_EQ(rc.wall_valid, 1);

    /* Pin preexisting 1s-resolution anchor mtime (22:00:01) to mimic stale stat on flush failure */
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, 0, 1);

    /* Continuous sceIoClose failures across 3.0s virtual time (> 1s lower_bound_speed threshold) */
    mock_set_fail_close(100);
    u32 probes_before = rc.probe_count;
    u64 prev_real_us = rc.now_real_us;
    u32 now_ms = init_ms;
    for (int i = 0; i < 300; i++) {
        emu_us += 10000ULL;
        mock_set_simulated_tick(emu_us);
        now_ms = real_clock_update(&rc, 1, NULL);
        ASSERT_TRUE(rc.now_real_us >= prev_real_us);
        prev_real_us = rc.now_real_us;
    }

    ASSERT_TRUE(rc.probe_count > probes_before);
    ASSERT_EQ(rc.subsecond_capable, 0);
    ASSERT_EQ(rc.wall_valid, 0);
    ASSERT_TRUE(now_ms >= 2900U && now_ms <= 3100U);
    ASSERT_TRUE(rc.speed_ratio >= 0.99 && rc.speed_ratio <= 1.01);

    /* Recover sceIoClose with updated 1s-resolution mtime: must reanchor without regression */
    mock_set_fail_close(0);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, 0, 5);
    u64 real_before_recovery = rc.now_real_us;
    for (int i = 0; i < 60; i++) {
        emu_us += 10000ULL;
        mock_set_simulated_tick(emu_us);
        real_clock_update(&rc, 1, NULL);
        ASSERT_TRUE(rc.now_real_us >= prev_real_us);
        prev_real_us = rc.now_real_us;
    }

    ASSERT_EQ(rc.subsecond_capable, 0);
    ASSERT_EQ(rc.wall_valid, 1);
    ASSERT_TRUE(rc.now_real_us > real_before_recovery);

    /* Also exercise REAL_CLOCK_SUSPEND_JUMP_US (d_host_us >= 10s -> real_clock.c L93-100),
     * backward emu jump (L88, L235) and urgent retry probe path (L253) */
    s_host_us = clock_provider_civil_to_epoch_us(2026, 11, 27, 21, 0, 0, 0);
    s_emu_us = 1000000ULL;
    clock_provider_set_mock_backend(integ_mock_wall_fn, integ_mock_emu_fn);
    real_clock_init(&rc);
    real_clock_update(&rc, 1, NULL);
    s_host_us += 15000000ULL; /* 15s suspend jump */
    s_emu_us += 100000ULL;
    real_clock_update(&rc, 1, NULL);
    s_emu_us -= 500000ULL; /* Backward emu jump -> L88, L235 */
    real_clock_update(&rc, 1, NULL);

    mock_vfs_reset();
    clock_provider_reset_backend();
}

void run_clock_integration_tests(void) {
    RUN_TEST(test_integ_t11e_below_4pct_1pct);
    RUN_TEST(test_integ_t11e_below_4pct_2pct);
    RUN_TEST(test_integ_t11e_below_4pct_3pct);
    RUN_TEST(test_integ_t11f_3pct_to_5pct);
    RUN_TEST(test_integ_regression_3pct_5pct_3pct);
    RUN_TEST(test_integ_real_clock_below_5pct_limitation);
    RUN_TEST(test_integ_strategy_a_close_failure_fallback_and_recovery);
}
