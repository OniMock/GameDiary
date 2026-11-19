/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Clock Filter 11-State Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "clock_filter.h"

static void init_sample_times(HostWallTime *wall, VirtualEmuTime *emu, u64 epoch, u64 emu_us) {
    memset(wall, 0, sizeof(HostWallTime));
    wall->is_valid = 1;
    wall->epoch_sec = epoch;
    wall->year = 2026;
    wall->month = 11;
    wall->day = 18;
    wall->hour = 21;
    wall->minute = 0;
    wall->second = (u8)(epoch % 60);

    memset(emu, 0, sizeof(VirtualEmuTime));
    emu->emu_time_us = emu_us;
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

    clock_filter_init(NULL); /* Should not crash */
}

TEST_CASE(test_clock_filter_boot_stabilizing) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL + (i * 1000000ULL));
        ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
        ASSERT_EQ(out.current_state, CLOCK_STATE_BOOT_STABILIZING);
        ASSERT_EQ(out.credited_duration_s, 0);
    }
    ASSERT_TRUE(ctx.is_initialized);
}

TEST_CASE(test_clock_filter_active_nominal) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    /* Pass stabilizing */
    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* Nominal tick */
    init_sample_times(&wall, &emu, 1005, 6000000ULL);
    ASSERT_EQ(clock_filter_process_tick(&ctx, &wall, &emu, 0, &out), GDIARY_OK);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);
    ASSERT_EQ(out.credited_duration_s, 1);
    ASSERT_EQ(out.flags, JRNL_FLAG_NOMINAL);
}

TEST_CASE(test_clock_filter_emu_paused) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* Pause sample 1 (jitter handling) */
    init_sample_times(&wall, &emu, 1005, 5000100ULL); /* Only 100us advance */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ACTIVE_NOMINAL);

    /* Pause sample 2 (confirmed pause) */
    init_sample_times(&wall, &emu, 1006, 5000200ULL);
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(out.credited_duration_s, 0);
    ASSERT_EQ(out.discarded_duration_s, 1);

    /* Pause sample 3 (sustained pause state) */
    init_sample_times(&wall, &emu, 1007, 5000300ULL);
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PAUSED);
    ASSERT_EQ(out.credited_duration_s, 0);
}

TEST_CASE(test_clock_filter_fast_forward_canonical_metric) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* Turbo 4x (4s virtual in 1s host) for 3 cycles */
    for (int i = 0; i < 3; i++) {
        init_sample_times(&wall, &emu, 1005 + i, 5000000ULL + ((i + 1) * 4000000ULL));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* 3rd sample enters CLOCK_STATE_FAST_FORWARD */
    ASSERT_EQ(out.current_state, CLOCK_STATE_FAST_FORWARD);
    /* Canonical metric: min(Delta_host, Delta_sim) = 1s civil */
    ASSERT_EQ(out.credited_duration_s, 1);
    ASSERT_EQ(out.turbo_excess_s, 3);
    ASSERT_EQ(out.flags, JRNL_FLAG_TURBO_CLAMP);

    /* 4th sample (sustained turbo) */
    init_sample_times(&wall, &emu, 1008, 5000000ULL + (4 * 4000000ULL));
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_FAST_FORWARD);
    ASSERT_EQ(out.credited_duration_s, 1);
}

TEST_CASE(test_clock_filter_slow_motion_and_lag) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* Slow motion ratio 0.6 for 3 samples (0.6s sim per 1s host) */
    for (int i = 0; i < 3; i++) {
        init_sample_times(&wall, &emu, 1005 + i, 5000000ULL + ((i + 1) * 600000ULL));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }
    ASSERT_EQ(out.current_state, CLOCK_STATE_SLOW_MOTION);

    /* 4th sample (sustained slow motion) */
    init_sample_times(&wall, &emu, 1008, 5000000ULL + (4 * 600000ULL));
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_SLOW_MOTION);

    /* Reset consecutive samples counter to test transition into perf degradation */
    ctx.consecutive_samples = 0;
    ctx.state = CLOCK_STATE_ACTIVE_NOMINAL;

    /* Perf degradation ratio 0.2 for 3 samples (0.2s sim per 1s host) */
    for (int i = 0; i < 3; i++) {
        init_sample_times(&wall, &emu, 1009 + i, 7400000ULL + ((i + 1) * 200000ULL));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PERF_DEGRADATION);

    /* 4th sample (sustained perf degradation) */
    init_sample_times(&wall, &emu, 1012, 7400000ULL + (4 * 200000ULL));
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_EMU_PERF_DEGRADATION);
}

TEST_CASE(test_clock_filter_thread_starvation) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* 3s elapsed in sync on both host and sim */
    init_sample_times(&wall, &emu, 1007, 8000000ULL);
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_THREAD_STARVATION);
    ASSERT_EQ(out.credited_duration_s, 3);
}

TEST_CASE(test_clock_filter_discontinuity) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* Forward jump 41s */
    init_sample_times(&wall, &emu, 1045, 6000000ULL);
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);
    ASSERT_EQ(out.credited_duration_s, 0);
    ASSERT_EQ(out.flags, JRNL_FLAG_DISCONTINUITY);

    /* Backward jump on separate stabilized context */
    ClockFilterContext ctx2;
    clock_filter_init(&ctx2);
    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx2, &wall, &emu, 0, &out);
    }
    init_sample_times(&wall, &emu, 900, 6000000ULL);
    clock_filter_process_tick(&ctx2, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_WALL_CLOCK_DISCONTINUITY);
}

TEST_CASE(test_clock_filter_rollback_signaled) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    init_sample_times(&wall, &emu, 1000, 1000000ULL);
    clock_filter_process_tick(&ctx, &wall, &emu, 1, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_ROLLBACK_DETECTED);
    ASSERT_EQ(out.flags, JRNL_FLAG_ROLLBACK_RECONCILED);
    ASSERT_EQ(out.credited_duration_s, 0);
}

TEST_CASE(test_clock_filter_clock_failure) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* Wall clock invalid (sceIoGetstat error) */
    init_sample_times(&wall, &emu, 1005, 6000000ULL);
    wall.is_valid = 0;

    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_CLOCK_FAILURE);
    ASSERT_EQ(out.wall_status, JRNL_FLAG_WALL_UNAVAIL);
    ASSERT_EQ(out.flags, JRNL_FLAG_WALL_UNAVAIL);
    ASSERT_EQ(out.credited_duration_s, 1);

    /* Small advance (< 800ms) with clock failure credits 0 */
    emu.emu_time_us = 6200000ULL;
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.credited_duration_s, 0);

    /* Emu regression during clock failure */
    emu.emu_time_us = 5000000ULL;
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.credited_duration_s, 0);
}

TEST_CASE(test_clock_filter_ambiguous_and_soft_reset) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);

    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }

    /* Soft reset: emu time regresses */
    init_sample_times(&wall, &emu, 1005, 500000ULL); /* Regressed from 5000000 */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    /* ratio is 0 -> pause or ambiguous */
    ASSERT_TRUE(out.current_state == CLOCK_STATE_EMU_PAUSED || out.current_state == CLOCK_STATE_ACTIVE_NOMINAL);

    /* Ambiguous ratio between 1.15 and 1.5 */
    init_sample_times(&wall, &emu, 1006, 500000ULL + 1300000ULL); /* 1.3 ratio */
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_AMBIGUOUS_DRIFT);
    ASSERT_EQ(out.indeterminate_duration_s, 1);
    ASSERT_EQ(out.flags, JRNL_FLAG_TIME_AMBIGUOUS);
}

TEST_CASE(test_clock_filter_restabilize) {
    ClockFilterContext ctx;
    clock_filter_init(&ctx);
    HostWallTime wall;
    VirtualEmuTime emu;
    ClockFilterOutput out;

    for (int i = 0; i < 5; i++) {
        init_sample_times(&wall, &emu, 1000 + i, 1000000ULL * (i + 1));
        clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    }
    ASSERT_EQ(ctx.is_initialized, 1);

    /* Re-enter stabilizing */
    ctx.state = CLOCK_STATE_BOOT_STABILIZING;
    init_sample_times(&wall, &emu, 1010, 8000000ULL);
    clock_filter_process_tick(&ctx, &wall, &emu, 0, &out);
    ASSERT_EQ(out.current_state, CLOCK_STATE_BOOT_STABILIZING);
    ASSERT_EQ(out.discarded_duration_s, 6); /* 1010 - 1004 */
}

void run_clock_filter_tests(void) {
    RUN_TEST(test_clock_filter_null_args);
    RUN_TEST(test_clock_filter_boot_stabilizing);
    RUN_TEST(test_clock_filter_active_nominal);
    RUN_TEST(test_clock_filter_emu_paused);
    RUN_TEST(test_clock_filter_fast_forward_canonical_metric);
    RUN_TEST(test_clock_filter_slow_motion_and_lag);
    RUN_TEST(test_clock_filter_thread_starvation);
    RUN_TEST(test_clock_filter_discontinuity);
    RUN_TEST(test_clock_filter_rollback_signaled);
    RUN_TEST(test_clock_filter_clock_failure);
    RUN_TEST(test_clock_filter_ambiguous_and_soft_reset);
    RUN_TEST(test_clock_filter_restabilize);
}
