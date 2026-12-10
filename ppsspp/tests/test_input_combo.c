/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Unit Tests for Controller Input Combo
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "mock_pspkernel.h"
#include "input_combo.h"
#include "real_clock.h"
#include "clock_provider.h"
#include "clock_filter.h"
#include "osd_notification.h"

#define COMBO_BUTTONS (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | PSP_CTRL_SELECT)

/* Controlled fake clock state for B7 tests */
static u64 g_fake_host_us = 1795000000000000ULL;
static u64 g_fake_emu_us = 100000000ULL;
static int g_fake_wall_fail = 0;
static int g_fake_emu_fail = 0;
static int g_fake_1s_quant = 0;

static int fake_wall_fn(const char *anchor, HostWallTime *out_time) {
    (void)anchor;
    if (g_fake_wall_fail) {
        out_time->is_valid = 0;
        return GDIARY_ERR_IO;
    }
    u64 sec = g_fake_host_us / 1000000ULL;
    u32 usec = g_fake_1s_quant ? 0U : (u32)(g_fake_host_us % 1000000ULL);
    out_time->year = 2026;
    out_time->month = 11;
    out_time->day = 26;
    out_time->hour = 12;
    out_time->minute = 0;
    out_time->second = 0;
    out_time->microsecond = usec;
    out_time->epoch_sec = sec;
    out_time->is_valid = 1;
    return GDIARY_OK;
}

static int fake_emu_fn(VirtualEmuTime *out_time) {
    if (g_fake_emu_fail) {
        return GDIARY_ERR_IO;
    }
    out_time->emu_time_us = g_fake_emu_us;
    return GDIARY_OK;
}

static void reset_fake_clocks(void) {
    g_fake_host_us = 1795000000000000ULL;
    g_fake_emu_us = 100000000ULL;
    g_fake_wall_fail = 0;
    g_fake_emu_fail = 0;
    g_fake_1s_quant = 0;
    clock_provider_set_mock_backend(fake_wall_fn, fake_emu_fn);
}

static void test_input_combo_disabled(void) {
    input_combo_reset();
    mock_ctrl_set_buttons(COMBO_BUTTONS);

    /* When hotkey_enabled is 0, should never fire even if held indefinitely */
    ASSERT_EQ(input_combo_poll(1000, 0), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(5000, 0), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(10000, 0), INPUT_COMBO_NONE);
}

static void test_input_combo_partial_press(void) {
    input_combo_reset();

    /* No buttons */
    mock_ctrl_set_buttons(0);
    ASSERT_EQ(input_combo_poll(1000, 1), INPUT_COMBO_NONE);

    /* Only L + R (missing SELECT) */
    mock_ctrl_set_buttons(PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER);
    ASSERT_EQ(input_combo_poll(1500, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(4000, 1), INPUT_COMBO_NONE);

    /* Only SELECT */
    mock_ctrl_set_buttons(PSP_CTRL_SELECT);
    ASSERT_EQ(input_combo_poll(5000, 1), INPUT_COMBO_NONE);

    /* Only L + SELECT (missing R) */
    mock_ctrl_set_buttons(PSP_CTRL_LTRIGGER | PSP_CTRL_SELECT);
    ASSERT_EQ(input_combo_poll(6000, 1), INPUT_COMBO_NONE);
}

static void test_input_combo_hold_threshold_and_debounce(void) {
    input_combo_reset();

    /* Press full combo at t=1000 */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(1000, 1), INPUT_COMBO_NONE);

    /* Advance 1000ms (t=2000, held 1000ms < 2000ms) */
    ASSERT_EQ(input_combo_poll(2000, 1), INPUT_COMBO_NONE);

    /* Advance to 1999ms held (t=2999) */
    ASSERT_EQ(input_combo_poll(2999, 1), INPUT_COMBO_NONE);

    /* Advance to exactly 2000ms held (t=3000) -> Must trigger TOGGLE! */
    ASSERT_EQ(input_combo_poll(3000, 1), INPUT_COMBO_TOGGLE);

    /* Continuous hold -> Must NOT fire again (debounce) */
    ASSERT_EQ(input_combo_poll(3050, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(3500, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(6000, 1), INPUT_COMBO_NONE);
}

static void test_input_combo_release_and_reactivation(void) {
    input_combo_reset();

    /* Initial trigger at t=3000 */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    input_combo_poll(1000, 1);
    ASSERT_EQ(input_combo_poll(3000, 1), INPUT_COMBO_TOGGLE);

    /* Still holding at t=3100 -> NONE */
    ASSERT_EQ(input_combo_poll(3100, 1), INPUT_COMBO_NONE);

    /* Release all buttons at t=3200 */
    mock_ctrl_set_buttons(0);
    ASSERT_EQ(input_combo_poll(3200, 1), INPUT_COMBO_NONE);

    /* Press again at t=4000 -> starts fresh hold cycle */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(4000, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(5500, 1), INPUT_COMBO_NONE);

    /* Reaches 2.0s at t=6000 -> Must fire TOGGLE again */
    ASSERT_EQ(input_combo_poll(6000, 1), INPUT_COMBO_TOGGLE);

    /* Still holding -> NONE */
    ASSERT_EQ(input_combo_poll(6100, 1), INPUT_COMBO_NONE);
}

static void test_input_combo_interrupted_hold(void) {
    input_combo_reset();

    /* Press combo at t=1000 */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(1000, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(2500, 1), INPUT_COMBO_NONE); /* Held 1500ms */

    /* Release R trigger at t=2600 */
    mock_ctrl_set_buttons(PSP_CTRL_LTRIGGER | PSP_CTRL_SELECT);
    ASSERT_EQ(input_combo_poll(2600, 1), INPUT_COMBO_NONE);

    /* Re-press R at t=2700 -> Hold counter reset, requires full 2000ms from t=2700 */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(2700, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(4699, 1), INPUT_COMBO_NONE); /* 1999ms from 2700 */

    /* Reaches 2000ms at t=4700 -> Fires TOGGLE */
    ASSERT_EQ(input_combo_poll(4700, 1), INPUT_COMBO_TOGGLE);
}

/* T-B7-01: Slow Motion 20% (0.20x) -> fires near ~2.0s real, NOT 10.0s real */
static void test_b7_slow_motion_20_percent(void) {
    reset_fake_clocks();
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();
    mock_ctrl_set_buttons(0);

    real_clock_update(&rc, 0, NULL);

    /* Hold combo in 20% slow motion: each 10ms virtual slice = 50ms real */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    u64 real_elapsed_ms = 0;
    int fired = 0;
    for (int step = 0; step < 120; step++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 50000ULL;
        real_elapsed_ms += 50ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            fired = 1;
            break;
        }
    }
    ASSERT_TRUE(fired == 1);
    ASSERT_TRUE(real_elapsed_ms >= 1500ULL && real_elapsed_ms <= 2600ULL);
    clock_provider_reset_backend();
}

/* T-B7-02: Turbo 5x (5.0x) -> fires near ~2.0s real, NOT ~0.4s real */
static void test_b7_turbo_5x(void) {
    reset_fake_clocks();
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();
    mock_ctrl_set_buttons(0);

    real_clock_update(&rc, 0, NULL);

    /* Hold combo in 5x turbo: each 10ms virtual slice = 2ms real */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    u64 real_elapsed_ms = 0;
    int fired = 0;
    for (int step = 0; step < 1500; step++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 2000ULL;
        real_elapsed_ms += 2ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            fired = 1;
            break;
        }
    }
    ASSERT_TRUE(fired == 1);
    ASSERT_TRUE(real_elapsed_ms >= 1500ULL && real_elapsed_ms <= 2500ULL);
    clock_provider_reset_backend();
}

/* T-B7-03: Tracker DORMANT (tracker_core_tick NOT called) under Slow-Mo & Turbo */
static void test_b7_dormant_no_tracker_tick(void) {
    reset_fake_clocks();
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();

    /* Simulate DORMANT: no tracker_core_tick() calls, speed switches to 0.2x */
    real_clock_update(&rc, 0, NULL);
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    u64 real_ms = 0;
    int fired = 0;
    for (int i = 0; i < 100; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 50000ULL;
        real_ms += 50ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            fired = 1;
            break;
        }
    }
    ASSERT_TRUE(fired == 1);
    ASSERT_TRUE(real_ms >= 1500ULL && real_ms <= 2600ULL);
    clock_provider_reset_backend();
}

/* T-B7-04: CLOCK_SOURCE_ERROR -> UI hotkey remains responsive, zero playtime credited */
static void test_b7_clock_source_error_fallback(void) {
    reset_fake_clocks();
    RealClockContext rc;
    real_clock_init(&rc);
    ClockFilterContext cf;
    clock_filter_init(&cf);
    input_combo_reset();

    real_clock_update(&rc, 0, NULL);

    /* Simulate anchor failure */
    g_fake_wall_fail = 1;
    mock_ctrl_set_buttons(COMBO_BUTTONS);

    int fired = 0;
    u32 credited_s = 0;
    for (int i = 0; i < 250; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 10000ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            fired = 1;
        }
        if ((i % 25) == 0) {
            HostWallTime w;
            VirtualEmuTime e;
            ClockFilterOutput out;
            clock_provider_probe_wall_time(&w);
            clock_provider_get_emu_time(&e);
            clock_filter_process_tick(&cf, &w, &e, 0, &out);
            credited_s += out.credited_duration_s;
        }
    }
    ASSERT_TRUE(fired == 1);
    ASSERT_EQ(credited_s, 0U);
    ASSERT_EQ(cf.state, CLOCK_STATE_CLOCK_SOURCE_ERROR);
    clock_provider_reset_backend();
}

/* T-B7-05: 1-second mtime resolution (Linux / Android SAF) */
static void test_b7_1s_filesystem_resolution(void) {
    reset_fake_clocks();
    g_fake_1s_quant = 1;
    /* Start near 0.95s boundary to test premature second-flip resistance */
    g_fake_host_us = 1795000000950000ULL;

    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();
    real_clock_update(&rc, 0, NULL);

    /* Nominal 1x: must NOT fire prematurely around 1.0s */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    u64 real_ms = 0;
    int fired = 0;
    for (int i = 0; i < 300; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 10000ULL;
        real_ms += 10ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            fired = 1;
            break;
        }
    }
    ASSERT_TRUE(fired == 1);
    ASSERT_TRUE(real_ms >= 1800ULL && real_ms <= 2400ULL);

    /* Turbo 5x on 1s FS: must NOT fire at 0.4s */
    real_clock_init(&rc);
    input_combo_reset();
    g_fake_host_us = 1795000000000000ULL;
    real_clock_update(&rc, 0, NULL);
    real_ms = 0;
    fired = 0;
    for (int i = 0; i < 1500; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 2000ULL;
        real_ms += 2ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            fired = 1;
            break;
        }
    }
    ASSERT_TRUE(fired == 1);
    ASSERT_TRUE(real_ms >= 1000ULL && real_ms <= 2600ULL);

    /* Slow Motion 20% on 1s FS: must NOT require 10s */
    real_clock_init(&rc);
    input_combo_reset();
    g_fake_host_us = 1795000000000000ULL;
    real_clock_update(&rc, 0, NULL);
    real_ms = 0;
    fired = 0;
    for (int i = 0; i < 150; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 50000ULL;
        real_ms += 50ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            fired = 1;
            break;
        }
    }
    ASSERT_TRUE(fired == 1);
    ASSERT_TRUE(real_ms <= 4500ULL);
    clock_provider_reset_backend();
}

/* T-B7-06: Load State during hold cancels hold & OSD fallback respects ~6.5s real */
static void test_b7_load_state_during_hold_and_osd(void) {
    reset_fake_clocks();
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();
    osd_notification_init();
    osd_notification_test_reset_hook();

    real_clock_update(&rc, 0, NULL);

    /* Hold for 1500ms */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    for (int i = 0; i < 150; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 10000ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        ASSERT_EQ(input_combo_poll(now_ms, 1), INPUT_COMBO_NONE);
    }
    ASSERT_EQ(input_combo_is_holding(), 1);

    /* Simulate Load State (emu regression): must cancel hold, no spurious fire even if still held */
    g_fake_emu_us -= 500000ULL;
    int regressed = 0;
    u32 after_load_ms = real_clock_update(&rc, 1, &regressed);
    ASSERT_EQ(regressed, 1);
    input_combo_cancel_hold();
    ASSERT_EQ(input_combo_is_holding(), 0);

    /* Continue holding for another 2500ms without releasing -> must NOT fire */
    for (int i = 0; i < 250; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 10000ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        ASSERT_EQ(input_combo_poll(now_ms, 1), INPUT_COMBO_NONE);
    }

    /* Release and press fresh for 2000ms -> now fires */
    mock_ctrl_set_buttons(0);
    input_combo_poll(after_load_ms + 2510U, 1);
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(after_load_ms + 2520U, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(after_load_ms + 4520U, 1), INPUT_COMBO_TOGGLE);

    /* Verify OSD fallback stays active for ~6.5s real under Slow-Mo 20% */
    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    osd_notification_show("GameDiary Tracker ON", 1);
    u32 osd_start_ms = real_clock_update(&rc, 1, NULL);
    ASSERT_EQ(osd_notification_is_active(osd_start_ms), 1);
    u64 osd_real_ms = 0;
    u32 osd_now_ms = osd_start_ms;
    while (osd_notification_is_active(osd_now_ms)) {
        osd_notification_render(osd_now_ms);
        if (!osd_notification_is_banner_pending()) break;
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 50000ULL;
        osd_real_ms += 50ULL;
        osd_now_ms = real_clock_update(&rc, 1, NULL);
        if (osd_real_ms > 15000ULL) break;
    }
    u32 sample_px = fb[(236 + 5) * 512 + (14 + 100)];
    mock_display_set_framebuf(NULL, 0, 0);
    free(fb);
    clock_provider_reset_backend();

    ASSERT_TRUE(sample_px != 0U);
    ASSERT_EQ(osd_notification_test_get_first_draw_done(), 1);
    ASSERT_TRUE(osd_notification_test_get_rendered_frames() > 0U);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() >= 6500000U);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_TRUE(osd_real_ms >= 5500ULL && osd_real_ms <= 7500ULL);
}

/* Additional edge cases: u32 overflow, wall regression, speed transitions, UI emu failure */
static void test_b7_edge_cases_overflow_regression_transitions(void) {
    reset_fake_clocks();
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();

    /* 1. u32 wraparound in input_combo_poll */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(0xFFFFFF00U, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(0x00000600U, 1), INPUT_COMBO_NONE); /* 1792ms */
    ASSERT_EQ(input_combo_poll(0x000006D0U, 1), INPUT_COMBO_TOGGLE); /* 2000ms */

    /* 2. Host wall clock regression -> now_real_ms stays monotonic */
    real_clock_init(&rc);
    u32 t1 = real_clock_update(&rc, 0, NULL);
    g_fake_emu_us += 300000ULL;
    g_fake_host_us += 300000ULL;
    u32 t2 = real_clock_update(&rc, 1, NULL);
    ASSERT_TRUE(t2 >= t1);
    g_fake_emu_us += 300000ULL;
    g_fake_host_us -= 5000000ULL; /* Host wall clock jumps backwards */
    u32 t3 = real_clock_update(&rc, 1, NULL);
    ASSERT_TRUE(t3 >= t2);

    /* 3. Immediate Slow-Mo -> Turbo transition and Turbo -> Slow-Mo */
    reset_fake_clocks();
    real_clock_init(&rc);
    real_clock_update(&rc, 0, NULL);
    for (int i = 0; i < 26; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 50000ULL; /* 0.2x */
        real_clock_update(&rc, 1, NULL);
    }
    double slow_speed = rc.speed_ratio;
    ASSERT_TRUE(slow_speed < 0.5);
    for (int i = 0; i < 300; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 2000ULL; /* 5.0x */
        real_clock_update(&rc, 1, NULL);
    }
    ASSERT_TRUE(rc.speed_ratio > 2.5);

    /* 4. UI emu clock failure -> safe monotonic return */
    u32 before_fail = real_clock_update(&rc, 0, NULL);
    g_fake_emu_fail = 1;
    u32 during_fail = real_clock_update(&rc, 1, NULL);
    ASSERT_EQ(during_fail, before_fail);

    clock_provider_reset_backend();
}

/* B7 Audit: OSD hook installed in Slow-Mo 20% and Turbo 5x, fallback in both, speed switch, Load State */
static void test_b7_osd_hook_and_fallback_across_speeds(void) {
    /* 1. Hook installed in Slow Motion 20% -> ~6.5s-7.6s real (vs ~32.5s virtual) */
    reset_fake_clocks();
    g_fake_host_us = 1795000000100000ULL; /* sub-second FS (Windows) */
    RealClockContext rc;
    real_clock_init(&rc);
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_install_hook();
    real_clock_update(&rc, 0, NULL);

    osd_notification_show("GameDiary Tracker ON", 1);
    u64 real_ms = 0;
    while (osd_notification_is_banner_pending()) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 50000ULL; /* 0.2x */
        real_ms += 50ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        osd_notification_set_real_time_ms(now_ms);
        /* 60Hz virtual frame every ~20ms emu */
        if ((g_fake_emu_us % 20000ULL) == 0) {
            osd_notification_test_feed_frame(now_ms * 1000U);
        }
        if (real_ms > 15000ULL) break;
    }
    clock_provider_reset_backend();
    ASSERT_TRUE(real_ms >= 5500ULL && real_ms <= 8000ULL);

    /* 2. Hook installed in Turbo 5x -> ~6.5s real */
    reset_fake_clocks();
    real_clock_init(&rc);
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_install_hook();
    real_clock_update(&rc, 0, NULL);

    osd_notification_show("GameDiary Tracker OFF", 0);
    real_ms = 0;
    while (osd_notification_is_banner_pending()) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 2000ULL; /* 5.0x */
        real_ms += 2ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        osd_notification_set_real_time_ms(now_ms);
        if ((g_fake_emu_us % 20000ULL) == 0) {
            osd_notification_test_feed_frame(now_ms * 1000U);
        }
        if (real_ms > 15000ULL) break;
    }
    ASSERT_TRUE(real_ms >= 5500ULL && real_ms <= 7500ULL);

    /* 3. Fallback (no hook) in Turbo 5x -> ~6.5s real */
    reset_fake_clocks();
    real_clock_init(&rc);
    osd_notification_init();
    osd_notification_test_reset_hook(); /* hook NOT installed */
    size_t fb3_size = 512 * 272 * 4;
    u32 *fb3 = (u32 *)malloc(fb3_size);
    ASSERT_TRUE(fb3 != NULL);
    memset(fb3, 0, fb3_size);
    mock_display_set_framebuf(fb3, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    u32 fb3_now_ms = real_clock_update(&rc, 0, NULL);
    osd_notification_set_real_time_ms(fb3_now_ms);
    osd_notification_show("GameDiary Tracker ON", 1);
    real_ms = 0;
    while (osd_notification_is_active(fb3_now_ms)) {
        osd_notification_render(fb3_now_ms);
        if (!osd_notification_is_banner_pending()) break;
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 2000ULL; /* 5.0x */
        real_ms += 2ULL;
        fb3_now_ms = real_clock_update(&rc, 1, NULL);
        osd_notification_set_real_time_ms(fb3_now_ms);
        if (real_ms > 15000ULL) break;
    }
    u32 sample_px3 = fb3[(236 + 5) * 512 + (14 + 100)];
    mock_display_set_framebuf(NULL, 0, 0);
    free(fb3);

    ASSERT_TRUE(sample_px3 != 0U);
    ASSERT_EQ(osd_notification_test_get_first_draw_done(), 1);
    ASSERT_TRUE(osd_notification_test_get_rendered_frames() > 0U);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() >= 6500000U);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_TRUE(real_ms >= 5500ULL && real_ms <= 7500ULL);

    /* 4. Speed change mid-display (Slow-Mo 20% -> Turbo 5x) with hook installed */
    reset_fake_clocks();
    real_clock_init(&rc);
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_install_hook();
    real_clock_update(&rc, 0, NULL);

    osd_notification_show("GameDiary Tracker ON", 1);
    real_ms = 0;
    while (osd_notification_is_banner_pending()) {
        g_fake_emu_us += 10000ULL;
        if (real_ms < 2500ULL) {
            g_fake_host_us += 50000ULL; /* 0.2x for first 2.5s */
            real_ms += 50ULL;
        } else {
            g_fake_host_us += 2000ULL;  /* 5.0x thereafter */
            real_ms += 2ULL;
        }
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        osd_notification_set_real_time_ms(now_ms);
        if ((g_fake_emu_us % 20000ULL) == 0) {
            osd_notification_test_feed_frame(now_ms * 1000U);
        }
        if (real_ms > 15000ULL) break;
    }
    ASSERT_TRUE(real_ms >= 5000ULL && real_ms <= 8000ULL);

    /* 5. OSD termination after Load State (emu regression + hook recovery) */
    reset_fake_clocks();
    real_clock_init(&rc);
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_install_hook();
    real_clock_update(&rc, 0, NULL);
    osd_notification_show("GameDiary Tracker ON", 1);
    for (int i = 0; i < 100; i++) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 10000ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        osd_notification_set_real_time_ms(now_ms);
        osd_notification_test_feed_frame(now_ms * 1000U);
    }
    ASSERT_EQ(osd_notification_is_banner_pending(), 1);
    g_fake_emu_us -= 500000ULL;
    int regressed = 0;
    u32 post_ls_ms = real_clock_update(&rc, 1, &regressed);
    ASSERT_EQ(regressed, 1);
    osd_notification_set_real_time_ms(post_ls_ms);
    osd_notification_test_simulate_hook_loss();
    ASSERT_EQ(osd_notification_install_hook(), OSD_HOOK_RECOVERED);
    osd_notification_show("GameDiary Tracker ON", 1);
    real_ms = 0;
    while (osd_notification_is_banner_pending()) {
        g_fake_emu_us += 10000ULL;
        g_fake_host_us += 10000ULL;
        real_ms += 10ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        osd_notification_set_real_time_ms(now_ms);
        osd_notification_test_feed_frame(now_ms * 1000U);
        if (real_ms > 10000ULL) break;
    }
    ASSERT_TRUE(real_ms >= 6000ULL && real_ms <= 7000ULL);
    clock_provider_reset_backend();
}

static InputComboEvent step_hotkey_main_order(RealClockContext *rc, u64 d_host_us, u64 d_emu_us, int *out_regressed) {
    g_fake_host_us += d_host_us;
    g_fake_emu_us  += d_emu_us;
    int ui_urgent = input_combo_is_holding() || input_combo_is_combo_pressed(1);
    int regressed = 0;
    u32 now_ms = real_clock_update(rc, ui_urgent, &regressed);
    if (out_regressed) *out_regressed = regressed;
    if (regressed) {
        input_combo_cancel_hold();
    }
    return input_combo_poll(now_ms, 1);
}

static void setup_0_2x_with_catchup_gap(RealClockContext *rc) {
    reset_fake_clocks();
    real_clock_init(rc);
    input_combo_reset();
    mock_ctrl_set_buttons(0);
    real_clock_update(rc, 0, NULL);

    /* Establish speed_ratio ~ 0.40 via 1st calibration, then advance idle @ 0.20x so d_host_us exceeds est_real_since_probe_us by ~1.0s */
    for (int i = 0; i < 4; i++) {
        step_hotkey_main_order(rc, 2500000ULL, 1000000ULL, NULL);
    }
    /* Idle @ 0.2x for 2.0s civil (400ms emu): est_real ~ 400ms/0.40 = 1.0s, d_host = 2.0s -> ~1.0s catch-up gap! */
    for (int i = 0; i < 40; i++) {
        step_hotkey_main_order(rc, 50000ULL, 10000ULL, NULL);
    }
}

static void test_t13a_catchup_anchor_0_2x_and_hold(void) {
    RealClockContext rc;

    /* Scenario A: 1s catch-up gap + press L+R+SELECT + release after 1.20s civil -> INPUT_COMBO_NONE */
    setup_0_2x_with_catchup_gap(&rc);
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    int fired_early = 0;
    for (int i = 0; i < 24; i++) { /* 24 * 50ms = 1.20s civil @ 0.2x (10ms emu/step) */
        if (step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL) == INPUT_COMBO_TOGGLE) {
            fired_early = 1;
        }
    }
    ASSERT_EQ(fired_early, 0);
    ASSERT_EQ(input_combo_is_holding(), 1);

    /* Scenario D: releasing any button (e.g. SELECT) cancels hold and clears state */
    mock_ctrl_set_buttons(PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER);
    ASSERT_EQ(step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_is_holding(), 0);
    ASSERT_EQ(input_combo_is_combo_pressed(1), 0);

    /* Scenario B: repeat Scenario A holding for 2.0s+ civil -> INPUT_COMBO_TOGGLE without premature trigger */
    setup_0_2x_with_catchup_gap(&rc);
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    u32 elapsed_ms = 0;
    u32 trigger_ms = 0;
    int triggers = 0;
    for (int i = 0; i < 60; i++) { /* up to 3.0s civil */
        elapsed_ms += 50U;
        if (step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL) == INPUT_COMBO_TOGGLE) {
            triggers++;
            if (trigger_ms == 0) trigger_ms = elapsed_ms;
        }
    }
    ASSERT_EQ(triggers, 1);
    ASSERT_TRUE(trigger_ms >= 1950U && trigger_ms <= 2200U);
    clock_provider_reset_backend();
}

static void test_t13a_clean_calibration_and_speeds(void) {
    const double speeds[3] = { 0.20, 1.00, 5.00 };
    for (int s = 0; s < 3; s++) {
        RealClockContext rc;
        reset_fake_clocks();
        real_clock_init(&rc);
        input_combo_reset();
        mock_ctrl_set_buttons(0);
        real_clock_update(&rc, 0, NULL);

        u64 step_emu_us = 10000ULL;
        u64 step_host_us = (u64)(10000.0 / speeds[s] + 0.5);
        for (u64 warmup_us = 0; warmup_us < 10000000ULL; warmup_us += step_host_us) {
            step_hotkey_main_order(&rc, step_host_us, step_emu_us, NULL);
        }

        /* Hold for 1.20s civil -> must NOT fire; then continue to 2.20s -> must fire once near 2.0s */
        mock_ctrl_set_buttons(COMBO_BUTTONS);
        u64 held_us = 0;
        u64 fired_us = 0;
        int triggers = 0;
        while (held_us < 2500000ULL) {
            held_us += step_host_us;
            if (step_hotkey_main_order(&rc, step_host_us, step_emu_us, NULL) == INPUT_COMBO_TOGGLE) {
                triggers++;
                if (fired_us == 0) fired_us = held_us;
            }
            if (held_us <= 1200000ULL) {
                ASSERT_EQ(triggers, 0);
            }
        }
        ASSERT_EQ(triggers, 1);
        printf("    [T13A_SPEED %.2fx] fired_us=%llu speed_ratio=%.4f\n",
               speeds[s], (unsigned long long)fired_us, rc.speed_ratio);
        ASSERT_TRUE(fired_us >= 1950000ULL && fired_us <= 2500000ULL);
    }
    clock_provider_reset_backend();
}

static void test_t13a_regressions_clock_loadstate_speed_transitions(void) {
    RealClockContext rc;
    reset_fake_clocks();
    real_clock_init(&rc);
    input_combo_reset();
    mock_ctrl_set_buttons(0);
    real_clock_update(&rc, 0, NULL);

    /* 1. Host wall-clock regression during hold must not trigger prematurely */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    for (int i = 0; i < 20; i++) { /* 1.0s @ 0.2x */
        ASSERT_EQ(step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL), INPUT_COMBO_NONE);
    }
    g_fake_host_us -= 5000000ULL; /* -5s host clock regression */
    for (int i = 0; i < 10; i++) { /* +0.5s -> total 1.5s civil, still < 2s */
        ASSERT_EQ(step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL), INPUT_COMBO_NONE);
    }

    /* 2. Load State (emu regression) mid-hold cancels hold and requires full release */
    g_fake_emu_us -= 200000ULL;
    int regressed = 0;
    ASSERT_EQ(step_hotkey_main_order(&rc, 50000ULL, 0ULL, &regressed), INPUT_COMBO_NONE);
    ASSERT_EQ(regressed, 1);
    ASSERT_EQ(input_combo_is_holding(), 0);
    for (int i = 0; i < 50; i++) { /* still held without release -> must NOT fire */
        ASSERT_EQ(step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL), INPUT_COMBO_NONE);
    }

    /* Release and re-press across 0.2x -> 5x -> 0.2x transition */
    mock_ctrl_set_buttons(0);
    ASSERT_EQ(step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL), INPUT_COMBO_NONE);
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    int triggers = 0;
    u64 held_us = 0;
    for (int i = 0; i < 20; i++) { /* 1.0s @ 0.2x */
        held_us += 50000ULL;
        if (step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL) == INPUT_COMBO_TOGGLE) triggers++;
    }
    ASSERT_EQ(triggers, 0);
    for (int i = 0; i < 500; i++) { /* 1.0s @ 5x (2ms host, 10ms emu) */
        held_us += 2000ULL;
        if (step_hotkey_main_order(&rc, 2000ULL, 10000ULL, NULL) == INPUT_COMBO_TOGGLE) triggers++;
    }
    for (int i = 0; i < 10; i++) { /* +0.5s @ 0.2x */
        held_us += 50000ULL;
        if (step_hotkey_main_order(&rc, 50000ULL, 10000ULL, NULL) == INPUT_COMBO_TOGGLE) triggers++;
    }
    ASSERT_EQ(triggers, 1);
    clock_provider_reset_backend();
}

static void test_rc_1s_fs_identical_mtime_and_long_anchor(void) {
    /* 1. Identical mtime (100 -> 102s) with 1.10s real time @ 0.40x must NOT reach 2.00s */
    reset_fake_clocks();
    g_fake_1s_quant = 1;
    g_fake_host_us = 1795000100950000ULL; /* t0 = 100.95s -> mtime 100s */
    RealClockContext rc;
    real_clock_init(&rc);
    u32 t_start = real_clock_update(&rc, 0, NULL);
    u32 prev = t_start;

    for (int i = 0; i < 44; i++) { /* 1.10s civil @ 0.40x (25ms host, 10ms emu) */
        g_fake_host_us += 25000ULL;
        g_fake_emu_us  += 10000ULL;
        u32 now = real_clock_update(&rc, 1, NULL);
        ASSERT_TRUE(now >= prev);
        prev = now;
    }
    ASSERT_TRUE((prev - t_start) < 2000U);

    /* 2. Long-term 600s run @ 1.0x on 1s FS: no cumulative 1s loss (< 1% error) */
    reset_fake_clocks();
    g_fake_1s_quant = 1;
    real_clock_init(&rc);
    u32 base_ms = real_clock_update(&rc, 0, NULL);
    for (int i = 0; i < 60000; i++) { /* 600s @ 10ms steps */
        g_fake_host_us += 10000ULL;
        g_fake_emu_us  += 10000ULL;
        prev = real_clock_update(&rc, 0, NULL);
    }
    u32 elapsed_ms = prev - base_ms;
    ASSERT_TRUE(elapsed_ms >= 594000U && elapsed_ms <= 606000U);
    clock_provider_reset_backend();
}

static void test_combo_1s_fs_no_early_fire_and_oscillation(void) {
    /* Short 1.10s hold across mtime 100.95 -> 102.05 must NOT fire */
    reset_fake_clocks();
    g_fake_1s_quant = 1;
    g_fake_host_us = 1795000100950000ULL;
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();
    real_clock_update(&rc, 0, NULL);

    mock_ctrl_set_buttons(COMBO_BUTTONS);
    int fired = 0;
    for (int i = 0; i < 44; i++) { /* 1.10s @ 0.40x */
        g_fake_host_us += 25000ULL;
        g_fake_emu_us  += 10000ULL;
        u32 now = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now, 1) == INPUT_COMBO_TOGGLE) fired++;
    }
    ASSERT_EQ(fired, 0);
    mock_ctrl_set_buttons(0);
    input_combo_poll(real_clock_update(&rc, 0, NULL), 1);

    /* 4 holds under oscillating <1x speeds (0.45x / 0.55x) */
    const double spds[4] = { 0.45, 0.55, 0.40, 0.50 };
    for (int r = 0; r < 4; r++) {
        u64 host_step = (u64)(10000.0 / spds[r]);
        mock_ctrl_set_buttons(COMBO_BUTTONS);
        int rep_fired = 0;
        for (int s = 0; s < 140; s++) { /* ~2.5s-3.5s civil */
            g_fake_host_us += host_step;
            g_fake_emu_us  += 10000ULL;
            u32 now = real_clock_update(&rc, 1, NULL);
            if (input_combo_poll(now, 1) == INPUT_COMBO_TOGGLE) rep_fired++;
        }
        ASSERT_EQ(rep_fired, 1);
        mock_ctrl_set_buttons(0);
        for (int s = 0; s < 20; s++) {
            g_fake_host_us += host_step;
            g_fake_emu_us  += 10000ULL;
            input_combo_poll(real_clock_update(&rc, 0, NULL), 1);
        }
    }
    clock_provider_reset_backend();
}

static void test_integ_1s_fs_clock_hotkey_and_osd_6500ms(void) {
    reset_fake_clocks();
    g_fake_1s_quant = 1;
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();
    osd_notification_init();
    osd_notification_test_reset_hook();

    u32 now = real_clock_update(&rc, 0, NULL);
    /* Warm up speed_ratio at 0.5x before hold */
    for (int i = 0; i < 200; i++) {
        g_fake_host_us += 20000ULL;
        g_fake_emu_us  += 10000ULL;
        now = real_clock_update(&rc, 0, NULL);
    }
    osd_notification_set_real_time_ms(now);

    mock_ctrl_set_buttons(COMBO_BUTTONS);
    int toggled = 0;
    for (int i = 0; i < 120; i++) { /* 2.4s @ 0.5x */
        g_fake_host_us += 20000ULL;
        g_fake_emu_us  += 10000ULL;
        now = real_clock_update(&rc, 1, NULL);
        osd_notification_set_real_time_ms(now);
        if (input_combo_poll(now, 1) == INPUT_COMBO_TOGGLE) {
            toggled++;
            osd_notification_show("GameDiary Tracker OFF", 0);
            break;
        }
    }
    ASSERT_EQ(toggled, 1);
    ASSERT_EQ(osd_notification_is_banner_pending(), 1);
    mock_ctrl_set_buttons(0);

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    u64 osd_civil_us = 0;
    while (osd_notification_is_banner_pending() && osd_civil_us < 10000000ULL) {
        g_fake_host_us += 20000ULL;
        g_fake_emu_us  += 10000ULL;
        osd_civil_us   += 20000ULL;
        now = real_clock_update(&rc, osd_notification_is_banner_pending(), NULL);
        osd_notification_set_real_time_ms(now);
        if (osd_notification_is_active(now)) {
            osd_notification_render(now);
        }
    }
    u32 sample_px = fb[(236 + 5) * 512 + (14 + 100)];
    mock_display_set_framebuf(NULL, 0, 0);
    free(fb);
    clock_provider_reset_backend();

    ASSERT_TRUE(sample_px != 0U);
    ASSERT_EQ(osd_notification_test_get_first_draw_done(), 1);
    ASSERT_TRUE(osd_notification_test_get_rendered_frames() > 0U);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() >= 6500000U);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_TRUE(osd_civil_us >= 6200000ULL && osd_civil_us <= 7000000ULL);
}

extern SceUInt main_test_compute_adaptive_wait_us(double speed_ratio, int ui_urgent);
extern int main_test_wait_tick_or_stop(SceUInt usec);
extern void main_test_set_running(int r);

static void test_input_combo_diag_summary(void) {
    input_combo_reset();
    InputComboDiagSummary dsum;
    while (input_combo_diag_pop_summary(&dsum)) {}

    /* Attempt 1: released early at 1500ms */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(1000, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(2500, 1), INPUT_COMBO_NONE);
    mock_ctrl_set_buttons(0);
    ASSERT_EQ(input_combo_poll(2510, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_diag_pop_summary(&dsum), 1);
    ASSERT_EQ((int)dsum.outcome, (int)INPUT_COMBO_OUTCOME_RELEASED);
    ASSERT_EQ(dsum.was_fired, 0);
    ASSERT_EQ(dsum.poll_count, 2U);
    ASSERT_EQ(dsum.max_gap_ms, 1500U);
    ASSERT_EQ(dsum.remaining_ms, 490U);

    /* Attempt 2: fired at 2000ms */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(3000, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_poll(5000, 1), INPUT_COMBO_TOGGLE);
    mock_ctrl_set_buttons(0);
    ASSERT_EQ(input_combo_poll(5050, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_diag_pop_summary(&dsum), 1);
    ASSERT_EQ((int)dsum.outcome, (int)INPUT_COMBO_OUTCOME_FIRED);
    ASSERT_EQ(dsum.was_fired, 1);
    ASSERT_EQ(dsum.fired_now_ms, 5000U);
    ASSERT_EQ(dsum.remaining_ms, 0U);
    ASSERT_EQ(input_combo_diag_pop_summary(&dsum), 0);
}

static void test_adaptive_wait_and_slow_emu_polling(void) {
    /* 1. Nominal (1.0x) and Turbo (5.0x) preserve 10ms slices */
    ASSERT_EQ(main_test_compute_adaptive_wait_us(1.0, 0), 10000U);
    ASSERT_EQ(main_test_compute_adaptive_wait_us(1.0, 1), 10000U);
    ASSERT_EQ(main_test_compute_adaptive_wait_us(5.0, 1), 10000U);

    /* 2. Slow emulation (0.07x): urgent ~25ms real (1750us emu), idle ~50ms real (3500us emu) */
    ASSERT_EQ(main_test_compute_adaptive_wait_us(0.07, 1), 1750U);
    ASSERT_EQ(main_test_compute_adaptive_wait_us(0.07, 0), 3500U);

    /* 3. Extreme slow emulation clamped at >= 1000us emu (no busy-loop) */
    ASSERT_EQ(main_test_compute_adaptive_wait_us(0.01, 1), 1250U);
    ASSERT_EQ(main_test_compute_adaptive_wait_us(0.05, 1), 1250U);

    /* 4. Slow emulation 0.15x on 1s FS with adaptive wait: 2.35s hold fires before release */
    reset_fake_clocks();
    g_fake_1s_quant = 1;
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();
    real_clock_update(&rc, 0, NULL);

    /* Warm up speed_ratio to ~0.15x without triggering 10s suspend-jump detector */
    for (int i = 0; i < 160; i++) { /* 8.0s @ 0.50x */
        g_fake_host_us += 50000ULL;
        g_fake_emu_us  += 25000ULL;
        real_clock_update(&rc, 0, NULL);
    }
    for (int i = 0; i < 120; i++) { /* 6.0s @ 0.15x */
        g_fake_host_us += 50000ULL;
        g_fake_emu_us  += 7500ULL;
        real_clock_update(&rc, 0, NULL);
    }

    mock_ctrl_set_buttons(COMBO_BUTTONS);
    int fired = 0;
    u64 civil_us = 0;
    while (civil_us < 2500000ULL) {
        u32 wait_emu = main_test_compute_adaptive_wait_us(rc.speed_ratio, 1);
        u64 step_host = (u64)((double)wait_emu / 0.15);
        g_fake_host_us += step_host;
        g_fake_emu_us  += wait_emu;
        civil_us       += step_host;
        u32 now = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now, 1) == INPUT_COMBO_TOGGLE) {
            fired++;
        }
    }
    ASSERT_EQ(fired, 1);

    /* 5. Short hold (1.5s) followed by long poll delay (800ms) after UP: MUST NOT fire retroactively */
    mock_ctrl_set_buttons(0);
    input_combo_poll(real_clock_update(&rc, 0, NULL), 1);
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    u32 t0 = real_clock_update(&rc, 1, NULL);
    ASSERT_EQ(input_combo_poll(t0, 1), INPUT_COMBO_NONE);
    g_fake_host_us += 1500000ULL;
    g_fake_emu_us  += 105000ULL;
    u32 t1 = real_clock_update(&rc, 1, NULL);
    ASSERT_EQ(input_combo_poll(t1, 1), INPUT_COMBO_NONE);
    /* Button released at 1.5s, next poll happens 800ms later (accum=2.3s >= 2.0s) */
    mock_ctrl_set_buttons(0);
    g_fake_host_us += 800000ULL;
    g_fake_emu_us  += 56000ULL;
    u32 t2 = real_clock_update(&rc, 1, NULL);
    ASSERT_EQ(input_combo_poll(t2, 1), INPUT_COMBO_NONE);

    /* 6. DOWN and UP between two polls: MUST NOT fire */
    mock_ctrl_set_buttons(0);
    ASSERT_EQ(input_combo_poll(t2 + 100U, 1), INPUT_COMBO_NONE);

    /* 7. Shutdown during wait returns immediately */
    main_test_set_running(0);
    ASSERT_EQ(main_test_wait_tick_or_stop(10000U), 1);
    main_test_set_running(1);
    clock_provider_reset_backend();
}

static void test_input_combo_diag_clock_and_disable_cancel(void) {
    InputComboDiagSummary dsum;
    input_combo_reset();
    while (input_combo_diag_pop_summary(&dsum)) {}
    mock_ctrl_set_buttons(0);
    ASSERT_EQ(input_combo_is_combo_pressed(0), 0);

    InputComboDiagClockSnap snap;
    memset(&snap, 0, sizeof(snap));
    snap.now_real_us = 1234567ULL;
    snap.speed_milli = 500U;
    snap.subsecond_capable = 1;
    input_combo_diag_record_clock(&snap);

    /* Hold -> Fire records start_clk and fired_clk */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    ASSERT_EQ(input_combo_poll(1000, 1), INPUT_COMBO_NONE);
    snap.now_real_us = 3234567ULL;
    input_combo_diag_record_clock(&snap);
    ASSERT_EQ(input_combo_poll(3000, 1), INPUT_COMBO_TOGGLE);
    mock_ctrl_set_buttons(0);
    ASSERT_EQ(input_combo_poll(3050, 1), INPUT_COMBO_NONE);
    ASSERT_EQ(input_combo_diag_pop_summary(&dsum), 1);
    ASSERT_EQ((int)dsum.outcome, (int)INPUT_COMBO_OUTCOME_FIRED);
    ASSERT_EQ(dsum.start_clk.now_real_us, 1234567ULL);
    ASSERT_EQ(dsum.fired_clk.now_real_us, 3234567ULL);

    /* Start new hold, then disable hotkey mid-hold -> INPUT_COMBO_OUTCOME_DISABLED */
    mock_ctrl_set_buttons(COMBO_BUTTONS);
    snap.now_real_us = 4000000ULL;
    input_combo_diag_record_clock(&snap);
    ASSERT_EQ(input_combo_poll(4000, 1), INPUT_COMBO_NONE);
    snap.now_real_us = 4500000ULL;
    input_combo_diag_record_clock(&snap);
    ASSERT_EQ(input_combo_poll(4500, 0), INPUT_COMBO_NONE);

    ASSERT_EQ(input_combo_diag_pop_summary(&dsum), 1);
    ASSERT_EQ((int)dsum.outcome, (int)INPUT_COMBO_OUTCOME_DISABLED);
    ASSERT_EQ(dsum.end_clk.now_real_us, 4500000ULL);
    mock_ctrl_set_buttons(0);
}

void run_test_input_combo(void) {
    RUN_TEST(test_input_combo_disabled);
    RUN_TEST(test_input_combo_partial_press);
    RUN_TEST(test_input_combo_hold_threshold_and_debounce);
    RUN_TEST(test_input_combo_release_and_reactivation);
    RUN_TEST(test_input_combo_interrupted_hold);
    RUN_TEST(test_b7_slow_motion_20_percent);
    RUN_TEST(test_b7_turbo_5x);
    RUN_TEST(test_b7_dormant_no_tracker_tick);
    RUN_TEST(test_b7_clock_source_error_fallback);
    RUN_TEST(test_b7_1s_filesystem_resolution);
    RUN_TEST(test_b7_load_state_during_hold_and_osd);
    RUN_TEST(test_b7_edge_cases_overflow_regression_transitions);
    RUN_TEST(test_b7_osd_hook_and_fallback_across_speeds);
    RUN_TEST(test_t13a_catchup_anchor_0_2x_and_hold);
    RUN_TEST(test_t13a_clean_calibration_and_speeds);
    RUN_TEST(test_t13a_regressions_clock_loadstate_speed_transitions);
    RUN_TEST(test_rc_1s_fs_identical_mtime_and_long_anchor);
    RUN_TEST(test_combo_1s_fs_no_early_fire_and_oscillation);
    RUN_TEST(test_integ_1s_fs_clock_hotkey_and_osd_6500ms);
    RUN_TEST(test_input_combo_diag_summary);
    RUN_TEST(test_adaptive_wait_and_slow_emu_polling);
    RUN_TEST(test_input_combo_diag_clock_and_disable_cancel);
}
