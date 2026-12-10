/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Model C Clock Filter Unit & Regression Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "clock_filter.h"

static void init_sample_times(HostWallTime *wall, VirtualEmuTime *emu, u64 epoch, u64 emu_us) {
    memset(wall, 0, sizeof(HostWallTime));
    wall->is_valid = 1;
    wall->epoch_sec = epoch;
    wall->microsecond = 0;
    wall->year = 2026;
    wall->month = 11;
    wall->day = 18;
    wall->hour = 21;
    wall->minute = (u8)((epoch / 60) % 60);
    wall->second = (u8)(epoch % 60);

    memset(emu, 0, sizeof(VirtualEmuTime));
    emu->emu_time_us = emu_us;
}

static void init_sample_times_us(HostWallTime *wall, VirtualEmuTime *emu, u64 host_us, u64 emu_us) {
    init_sample_times(wall, emu, host_us / 1000000ULL, emu_us);
    wall->microsecond = (u32)(host_us % 1000000ULL);
}

static void stabilize_2_samples(ClockFilterContext *ctx, u64 start_epoch, u64 start_emu) {
    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;
    for (int i = 0; i < 2; i++) {
        init_sample_times(&wall, &emu, start_epoch + (u64)i, start_emu + (u64)i * 1000000ULL);
        clock_filter_process_tick(ctx, &wall, &emu, 0, &out);
    }
}

TEST_CASE(test_clock_filter_null_args) {
    ClockFilterContext ctx;
    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    clock_filter_init(&ctx);
    init_sample_times(&wall, &emu, 1000, 1000000);

    ASSERT_EQ(clock_filter_process_tick(NULL, &wall, &emu, 0, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(clock_filter_process_tick(&ctx, NULL, &emu, 0, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, NULL, 0, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, NULL), GDIARY_ERR_INVALID_ARG);

    clock_filter_init(NULL);
}

TEST_CASE(test_clock_filter_boot_stabilizing) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 2; i++) {
        init_sample_times(&wall, &emu, 1000 + (u64)i, 1000000ULL + (u64)i * 1000000ULL);
        ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
        ASSERT_EQ(out.current_state, CLOCK_STATE_BOOT_STABILIZING);
        ASSERT_EQ(out.credited_duration_s, 0);
    }
    ASSERT_TRUE(ctx.is_initialized);
}

TEST_CASE(test_clock_filter_active_nominal) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    init_sample_times(&wall, &emu, 1002, 3000000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 1);
    ASSERT_EQ(out.flags, JRNL_FLAG_NOMINAL);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 1000000ULL);
}

TEST_CASE(test_clock_filter_emu_paused_and_suspended) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* Pause: CPU stalled (< 1000us) for 10s */
    init_sample_times(&wall, &emu, 1011, 2000100ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(out.credited_duration_s, 0);

    /* Host Suspended: 600s jump with 250ms virtual advance */
    init_sample_times(&wall, &emu, 1611, 2250100ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_HOST_SUSPENDED);
    ASSERT_EQ(out.credited_duration_s, 0);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 0ULL);
}

TEST_CASE(test_clock_filter_fast_forward_civil_cap) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* 5x Turbo: 5s virtual in 1s civil -> strictly capped to 1s */
    init_sample_times(&wall, &emu, 1002, 7000000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_FAST_FORWARD);
    ASSERT_EQ(out.credited_duration_s, 1);
    ASSERT_EQ(out.turbo_excess_s, 4);
    ASSERT_EQ(out.flags, JRNL_FLAG_TURBO_CLAMP);
}

TEST_CASE(test_clock_filter_slow_motion_50_20_5_and_1_percent) {
    /* 1. 50% and 20% slow-motion credit full civil time */
    ClockFilterContext ctx;
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* 50% speed: 500ms emu in 1s civil -> 1s credited */
    init_sample_times(&wall, &emu, 1002, 2500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 1);

    /* 20% speed: 200ms emu in 1s civil -> 1s credited */
    init_sample_times(&wall, &emu, 1003, 2700000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 1);

    /* 2. 5% slow-motion: 2-sample hysteresis confirms SLOW_ACTIVE and recovers pending */
    init_sample_times(&wall, &emu, 1008, 2950000ULL); /* 250ms in 5s -> ratio=0.05 */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    ASSERT_EQ(out.credited_duration_s, 0);

    init_sample_times(&wall, &emu, 1010, 3050000ULL); /* 100ms in 2s -> ratio=0.05 */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 7); /* 5s + 2s recovered */

    /* 3. 1% speed: < 0.04 ratio -> EMU_PAUSED from 1st probe (25s <= 30s) */
    init_sample_times(&wall, &emu, 1035, 3300000ULL); /* 250ms in 25s -> ratio=0.01 */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(out.credited_duration_s, 0);
}

TEST_CASE(test_clock_filter_positive_jumps_under_3600s_and_3600_boundary) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* +10s manual jump -> EMU_PAUSED, 0s credit, trusted_active_elapsed_us unchanged */
    init_sample_times(&wall, &emu, 1011, 2250000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(out.credited_duration_s, 0);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 0ULL);

    /* +30min (1800s) jump -> HOST_SUSPENDED, 0s credit, trusted_active_elapsed_us unchanged */
    init_sample_times(&wall, &emu, 2811, 2500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_HOST_SUSPENDED);
    ASSERT_EQ(out.credited_duration_s, 0);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 0ULL);

    /* Exactly 3600.000s -> CLOCK_STATE_WALL_CLOCK_DISCONTINUITY (>= 3600s) */
    init_sample_times(&wall, &emu, 6411, 2750000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);
    ASSERT_EQ(out.credited_duration_s, 0);
}

TEST_CASE(test_clock_filter_source_error_and_regression_isolation) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* Earn 1.5s on NTFS microsecond backend -> 1s credited, 500000us remainder */
    init_sample_times_us(&wall, &emu, 1002500000ULL, 3500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.credited_duration_s, 1);
    ASSERT_EQ(ctx.credit_remainder_us, 500000ULL);

    /* 1. Clock source error mid-session -> 0s credit, NO MIPS fallback, remainder preserved */
    wall.is_valid = 0;
    emu.emu_time_us = 4500000ULL;
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_CLOCK_SOURCE_ERROR);
    ASSERT_EQ(out.credited_duration_s, 0);
    ASSERT_EQ(ctx.credit_remainder_us, 500000ULL);

    /* Recovery requires 2 consecutive valid samples */
    init_sample_times_us(&wall, &emu, 1010000000ULL, 5500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_CLOCK_SOURCE_ERROR);
    ASSERT_EQ(out.credited_duration_s, 0);

    init_sample_times_us(&wall, &emu, 1010500000ULL, 6000000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_CLOCK_SOURCE_ERROR);
    ASSERT_EQ(out.credited_duration_s, 0);
    ASSERT_TRUE(ctx.state == CLOCK_STATE_ACTIVE_NOMINAL);

    /* Next active 500ms adds to preserved 500000us remainder -> 1s credited! */
    init_sample_times_us(&wall, &emu, 1011000000ULL, 6500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 1);
    ASSERT_EQ(ctx.credit_remainder_us, 0ULL);

    /* 2. Regressions interrupted by +3600s jump must reset consecutive_regressions */
    init_sample_times(&wall, &emu, 1005, 7500000ULL); /* reg 1 */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);

    init_sample_times(&wall, &emu, 1000, 8500000ULL); /* reg 2 */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);

    init_sample_times(&wall, &emu, 4600, 9500000ULL); /* +3600s positive jump resets regressions */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);
    ASSERT_EQ(ctx.consecutive_regressions, 0);

    init_sample_times(&wall, &emu, 4590, 10500000ULL); /* 1 isolated regression -> DISCONTINUITY, NOT SOURCE_ERROR */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);

    /* d_host_us == 0 preserves consecutive_regressions (1 + 0 + 1 + 1 -> SOURCE_ERROR) */
    init_sample_times(&wall, &emu, 4590, 10750000ULL); /* d_host == 0 */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    init_sample_times(&wall, &emu, 4580, 11000000ULL); /* reg 2 */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);
    init_sample_times(&wall, &emu, 4570, 11250000ULL); /* reg 3 -> SOURCE_ERROR */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_CLOCK_SOURCE_ERROR);
}

TEST_CASE(test_clock_filter_rollback_and_multibackend_phases) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* Intra-slice Load State (cur_emu < last_emu) must NOT be treated as EMU_PAUSED */
    init_sample_times(&wall, &emu, 1002, 500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 0);

    /* Explicit rollback signaled */
    init_sample_times(&wall, &emu, 1003, 1500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 1, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ROLLBACK_DETECTED);
    ASSERT_EQ(out.flags, JRNL_FLAG_ROLLBACK_RECONCILED);

    /* FAT32 (2s steps) with phase 0.90s at 100%: 0s inside boundary, 2s on step, exact total */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    u32 total = 0;
    for (int p = 0; p < 10; p++) {
        u64 step = 1002ULL + (u64)(p / 2) * 2ULL; /* 1002, 1002, 1004, 1004... */
        init_sample_times(&wall, &emu, step, 2000000ULL + (u64)(p + 1) * 1000000ULL);
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
        total += out.credited_duration_s;
    }
    ASSERT_EQ(total, 9U);
}

TEST_CASE(test_b4_short_pauses_and_transitions_matrix) {
    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;
    ClockFilterContext ctx;

    /* T-B4-02: 500ms pause + 250ms play (750ms host, 250ms emu -> ratio=0.333) then 250ms play (1.0)
     * Expected: partial credit 250ms + 250ms = 500ms (0s integer, remainder=500ms), 500ms pause discarded */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1001750000ULL, 2250000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1002000000ULL, 2500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 500000ULL);

    /* T-B4-03 / T-B4-10: 1s pause + 250ms play (1.25s host, 0.25s emu -> ratio=0.20) then 1s play */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1002250000ULL, 2250000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1003250000ULL, 3250000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 1250000ULL); /* 0.25s + 1.0s; 1.0s pause discarded! */
    ASSERT_EQ(out.credited_duration_s, 1U);

    /* T-B4-04 / T-B4-05: 2.5s pause and 15s pause */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1003750000ULL, 2250000ULL); /* 2.5s pause + 0.25s play */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1004000000ULL, 2500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 500000ULL); /* 2.5s pause discarded */
    init_sample_times_us(&wall, &emu, 1019000000ULL, 2500500ULL); /* 15s pause */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 500000ULL);

    /* T-B4-09 / T-B4-20: Turbo 5x -> 1s pause -> return to Turbo 5x */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1002000000ULL, 7000000ULL); /* 1s @ 5x */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_FAST_FORWARD);
    init_sample_times_us(&wall, &emu, 1003050000ULL, 7250000ULL); /* 1s pause + 0.05s @ 5x */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1004050000ULL, 12250000ULL); /* 1s @ 5x */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_FAST_FORWARD);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 2250000ULL); /* 1s + 0.25s + 1s; 0.8s pause discarded */

    /* T-B4-12 / T-B4-13: Save State rollback and wall-clock discontinuity during TRANSIENT_STALL */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1002250000ULL, 2250000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    /* Rollback signaled */
    init_sample_times_us(&wall, &emu, 1003000000ULL, 1500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 1, &out), GDIARY_OK);
    ASSERT_EQ(ctx.pending_stall_us, 0ULL);
    ASSERT_EQ(ctx.pending_stall_emu_us, 0ULL);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 0ULL);

    /* Discontinuity (< 0) during TRANSIENT_STALL (T-B4-13) */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1002250000ULL, 2250000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1001500000ULL, 2500000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);
    ASSERT_EQ(ctx.pending_stall_us, 0ULL);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 0ULL);

    /* T-B4-15: 10 repeated short pauses (1.0s pause + 1.0s play = 10s real play, 10s pause) */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    u64 h = 1001000000ULL;
    u64 e = 2000000ULL;
    u32 cred15 = 0;
    for (int i = 0; i < 10; i++) {
        h += 1250000ULL; e += 250000ULL; /* 1.0s pause + 0.25s play */
        init_sample_times_us(&wall, &emu, h, e);
        ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
        cred15 += out.credited_duration_s;

        h += 750000ULL; e += 750000ULL; /* 0.75s play */
        init_sample_times_us(&wall, &emu, h, e);
        ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
        cred15 += out.credited_duration_s;
    }
    /* Exactly 10s active credited out of 20s wall (0s error!) */
    ASSERT_EQ(cred15, 10U);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 10000000ULL);

    /* T-B4-16 / T-B4-17 / T-B4-18 / T-B4-19:
     * Pause (1s, ratio=0.20) followed by 50% Slow Motion (ratio=0.50 -> > 0.20*1.6=0.32):
     * Conservative partial credit on Sample 1 + full 50% Slow Motion on Sample 2 -> return to 100% */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1002250000ULL, 2250000ULL); /* 1s pause + 0.25s play (ratio=0.20) */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1003250000ULL, 2750000ULL); /* 1s @ 50% slow-mo (ratio=0.50) */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 1250000ULL); /* 0.25s + 1.0s; 1s pause NOT leaked into slow-mo */
    init_sample_times_us(&wall, &emu, 1004250000ULL, 3750000ULL); /* Return to 100% nominal */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 2250000ULL);
}

TEST_CASE(test_b10_floor_4_percent_and_reserved_enum_ids) {
    /* Verify exact numeric IDs of all 14 ClockFilterState values (9 emitted + 5 reserved) */
    ASSERT_EQ((int)CLOCK_STATE_BOOT_STABILIZING, 1);
    ASSERT_EQ((int)CLOCK_STATE_ACTIVE_NOMINAL, 2);
    ASSERT_EQ((int)CLOCK_STATE_EMU_PAUSED, 3);
    ASSERT_EQ((int)CLOCK_STATE_FAST_FORWARD, 4);
    ASSERT_EQ((int)CLOCK_STATE_SLOW_MOTION, 5);
    ASSERT_EQ((int)CLOCK_STATE_EMU_PERF_DEGRADATION, 6);
    ASSERT_EQ((int)CLOCK_STATE_THREAD_STARVATION, 7);
    ASSERT_EQ((int)CLOCK_STATE_WALL_CLOCK_DISCONTINUITY, 8);
    ASSERT_EQ((int)CLOCK_STATE_ROLLBACK_DETECTED, 9);
    ASSERT_EQ((int)CLOCK_STATE_CLOCK_FAILURE, 10);
    ASSERT_EQ((int)CLOCK_STATE_AMBIGUOUS_DRIFT, 11);
    ASSERT_EQ((int)CLOCK_STATE_TRANSIENT_STALL, 12);
    ASSERT_EQ((int)CLOCK_STATE_HOST_SUSPENDED, 13);
    ASSERT_EQ((int)CLOCK_STATE_CLOCK_SOURCE_ERROR, 14);
    ASSERT_TRUE(CLOCK_FILTER_MIN_ELIGIBLE_RATIO == 0.04);

    ClockFilterContext ctx;
    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* Exact 4% boundary (ratio == 0.04): eligible via 2-sample hysteresis */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1002000000ULL, 2040000ULL); /* 40ms in 1s -> 0.04 */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1003000000ULL, 2080000ULL); /* 40ms in 1s -> 0.04 */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 2U);

    /* Just below 4% (3.9%) and 1%: non-eligible -> EMU_PAUSED, 0s credit */
    init_sample_times_us(&wall, &emu, 1004000000ULL, 2119000ULL); /* 39ms in 1s -> 0.039 */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(out.credited_duration_s, 0U);

    init_sample_times_us(&wall, &emu, 1006000000ULL, 2139000ULL); /* 20ms in 2s -> 0.01 (1%) */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(out.credited_duration_s, 0U);
    ASSERT_EQ(ctx.trusted_active_elapsed_us, 2000000ULL);
}

TEST_CASE(test_b10_probe_interval_ema_and_5_percent_transitions) {
    ClockFilterContext ctx;
    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* 1. Probe interval bounds: min 10ms (ema=0.04), max 1000ms (ema>=4.0 or flip>=1s) */
    clock_filter_init(&ctx);
    ctx.ema_speed_ratio = 0.04;
    ASSERT_EQ(clock_filter_get_probe_interval_us(&ctx, 0ULL), 10000U);
    ctx.ema_speed_ratio = 1.0;
    ASSERT_EQ(clock_filter_get_probe_interval_us(&ctx, 0ULL), 250000U);
    ctx.ema_speed_ratio = 5.0;
    ASSERT_EQ(clock_filter_get_probe_interval_us(&ctx, 0ULL), 1000000U);
    ctx.ema_speed_ratio = 1.0;
    ASSERT_EQ(clock_filter_get_probe_interval_us(&ctx, 1000000ULL), 1000000U);

    /* Real pause (emu_since_probe < 10ms) must NOT probe even when wall_elapsed >= 1500ms */
    ASSERT_EQ(clock_filter_should_probe(&ctx, 0ULL, 0ULL, 5000U), 0);
    ASSERT_EQ(clock_filter_should_probe(&ctx, 9999ULL, 0ULL, 5000U), 0);
    /* Drop to 5%: after 1500ms wall with >= 10ms virtual, must probe to prevent false >6s pause */
    ASSERT_EQ(clock_filter_should_probe(&ctx, 75000ULL, 0ULL, 1500U), 1);

    /* 2. 5x Turbo -> 5% transition: without wall ceiling 500ms @ 5% would take 10s (>6s pause);
     *    with wall ceiling (1.5s), probe fires at 1.5s (75ms emu) and 5% is preserved! */
    clock_filter_init(&ctx);
    stabilize_2_samples(&ctx, 1000, 1000000ULL);
    init_sample_times_us(&wall, &emu, 1002000000ULL, 7000000ULL); /* 5x Turbo -> ema rises */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_FAST_FORWARD);
    ASSERT_TRUE(clock_filter_get_probe_interval_us(&ctx, 0ULL) > 300000U);

    ASSERT_EQ(clock_filter_should_probe(&ctx, 75000ULL, 0ULL, 1500U), 1);
    init_sample_times_us(&wall, &emu, 1003500000ULL, 7075000ULL); /* 75ms in 1.5s -> 0.05 */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1005000000ULL, 7150000ULL); /* 75ms in 1.5s -> 0.05 */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 3U); /* 1.5s + 1.5s recovered! */

    /* 3. 5% -> 100% -> 20% -> 5% -> real pause -> 5% */
    init_sample_times_us(&wall, &emu, 1006000000ULL, 8150000ULL); /* 100% */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    init_sample_times_us(&wall, &emu, 1007000000ULL, 8350000ULL); /* 20% */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    init_sample_times_us(&wall, &emu, 1008500000ULL, 8425000ULL); /* 5% (pending stall) */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1015500000ULL, 8425100ULL); /* 7s real pause -> discards stall */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(ctx.pending_stall_us, 0ULL);

    /* Recovery from real pause into 5% */
    init_sample_times_us(&wall, &emu, 1017000000ULL, 8500100ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1018500000ULL, 8575100ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);

    /* 4. < 4% (1%) -> 5% -> prolonged stall (>6s) -> recovery */
    init_sample_times_us(&wall, &emu, 1020500000ULL, 8595100ULL); /* 1% -> EMU_PAUSED */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    init_sample_times_us(&wall, &emu, 1022000000ULL, 8670100ULL); /* 5% */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_TRANSIENT_STALL);
    init_sample_times_us(&wall, &emu, 1029000000ULL, 8720100ULL); /* 7s stall (>6s) -> EMU_PAUSED */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(out.credited_duration_s, 0U);
    init_sample_times_us(&wall, &emu, 1030000000ULL, 9720100ULL); /* Recovery @ 100% */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 1U);
    /* Sustained slow-motion 5% -> 20% with pending stall (L265) */
    init_sample_times_us(&wall, &emu, 1031500000ULL, 9795100ULL); /* 1.5s wall, 75ms emu = 5% -> TRANSIENT_STALL */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    init_sample_times_us(&wall, &emu, 1032500000ULL, 9995100ULL); /* 1.0s wall, 200ms emu = 20% (<0.65) */
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);

    ASSERT_TRUE(ctx.ema_speed_ratio >= 0.04 && ctx.ema_speed_ratio <= 10.0);
}

void run_clock_filter_tests(void) {
    RUN_TEST(test_clock_filter_null_args);
    RUN_TEST(test_clock_filter_boot_stabilizing);
    RUN_TEST(test_clock_filter_active_nominal);
    RUN_TEST(test_clock_filter_emu_paused_and_suspended);
    RUN_TEST(test_clock_filter_fast_forward_civil_cap);
    RUN_TEST(test_clock_filter_slow_motion_50_20_5_and_1_percent);
    RUN_TEST(test_clock_filter_positive_jumps_under_3600s_and_3600_boundary);
    RUN_TEST(test_clock_filter_source_error_and_regression_isolation);
    RUN_TEST(test_clock_filter_rollback_and_multibackend_phases);
    RUN_TEST(test_b4_short_pauses_and_transitions_matrix);
    RUN_TEST(test_b10_floor_4_percent_and_reserved_enum_ids);
    RUN_TEST(test_b10_probe_interval_ema_and_5_percent_transitions);
}
