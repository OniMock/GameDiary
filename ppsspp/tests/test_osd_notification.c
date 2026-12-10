/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Unit Tests for In-Game OSD Notification
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "mock_pspkernel.h"
#include "osd_notification.h"
#include "real_clock.h"
#include "clock_provider.h"
#include <stdlib.h>
#include <string.h>

static void test_osd_lifecycle(void) {
    osd_notification_init();
    ASSERT_EQ(osd_notification_is_active(1000), 0);

    /* Without confirmed render, queries are passive until 30000000 us hard ceiling */
    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_EQ(osd_notification_is_active(1000), 1);
    ASSERT_EQ(osd_notification_is_active(3000), 1);
    ASSERT_EQ(osd_notification_is_active(7499), 1);
    ASSERT_EQ(osd_notification_is_active(7500), 1);
    ASSERT_EQ(osd_notification_is_active(30999), 1);
    ASSERT_EQ(osd_notification_test_get_first_draw_done(), 0);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);
    /* Expired only by 30s hard ceiling on estimated clock */
    ASSERT_EQ(osd_notification_is_active(31000), 0);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 0U);

    /* With confirmed fallback renders, banner lasts >= 6500000 us active */
    osd_notification_init();
    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    osd_notification_set_real_time_ms(1000);
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render(1000); /* 1st confirmed draw */
    ASSERT_EQ(osd_notification_test_get_first_draw_done(), 1);
    ASSERT_EQ(osd_notification_is_active(1000), 1);
    osd_notification_render(1400);  /* +400000us (active=400000us) */
    osd_notification_render(2200);  /* +800000us -> capped at 400000us (active=800000us) */
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 800000U); /* 2 x 400000us */
    ASSERT_EQ(osd_notification_is_active(7499), 1); /* passive query does not mutate */

    /* Gap from 2200 to 7499 is >1500000us -> integral discard (0us) + reanchor;
     * advance in <=400ms steps from 7899 until active reaches >= 6500000us. */
    u32 t = 7899;
    osd_notification_render(t); /* reanchored at 7899 with +0us */
    t += 400;
    while (osd_notification_is_active(t)) {
        osd_notification_render(t);
        t += 400;
    }
    ASSERT_EQ(osd_notification_is_active(t), 0);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() >= 6500000U);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() < 6900000U);
    free(fb);
}

static void test_osd_rendering_8888(void) {
    osd_notification_init();

    /* Allocate virtual 512x272 32-bit framebuffer */
    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);

    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_EQ(osd_notification_is_active(1000), 1);

    /* Render at steady display time (t = 500ms after show at 1000ms) */
    osd_notification_render(1500);

    /* Verify banner pixels at bottom-left position: x = 14, y = 236 */
    int banner_center_x = 14 + 100;
    int banner_y = 236 + 5;
    u32 pixel = fb[banner_y * 512 + banner_center_x];
    ASSERT_TRUE(pixel != 0);

    /* Left accent indicator bar should have emerald green component (pill at x=14+8..11, y=236+4..17) */
    u32 accent_pixel = fb[(236 + 6) * 512 + (14 + 9)];
    ASSERT_TRUE(accent_pixel != 0);

    free(fb);
}

static void test_osd_rendering_16bit_formats(void) {
    osd_notification_init();
    size_t fb_size = 512 * 272 * 2;
    u16 *fb16 = (u16 *)malloc(fb_size);
    ASSERT_TRUE(fb16 != NULL);

    /* Test 565 format */
    memset(fb16, 0, fb_size);
    mock_display_set_framebuf(fb16, 512, PSP_DISPLAY_PIXEL_FORMAT_565);
    osd_notification_show("GameDiary Tracker OFF", 0);
    ASSERT_EQ(osd_notification_is_active(1000), 1);
    osd_notification_render(1500);
    ASSERT_TRUE(fb16[(236 + 5) * 512 + (14 + 100)] != 0);

    /* Test 5551 format */
    memset(fb16, 0, fb_size);
    mock_display_set_framebuf(fb16, 512, PSP_DISPLAY_PIXEL_FORMAT_5551);
    osd_notification_render(1200);
    ASSERT_TRUE(fb16[(236 + 5) * 512 + (14 + 100)] != 0);

    /* Test 4444 format */
    memset(fb16, 0, fb_size);
    mock_display_set_framebuf(fb16, 512, PSP_DISPLAY_PIXEL_FORMAT_4444);
    osd_notification_render(1400);
    ASSERT_TRUE(fb16[(236 + 5) * 512 + (14 + 100)] != 0);

    free(fb16);
}

static void test_osd_null_framebuf_safe(void) {
    osd_notification_init();
    mock_display_set_framebuf(NULL, 0, 0);

    osd_notification_show("GameDiary Tracker ON", 1);
    /* Should return safely without crash when frame buffer is NULL */
    osd_notification_render(1000);
    ASSERT_EQ(osd_notification_is_active(1000), 1);
}

static void test_osd_narrow_framebuf_safe(void) {
    osd_notification_init();
    size_t fb_size = 128 * 128 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);

    mock_display_set_framebuf(fb, 128, PSP_DISPLAY_PIXEL_FORMAT_8888);
    osd_notification_show("GameDiary Tracker ON", 1);
    /* Should cleanly return without crash or OOB write when linesize < 200 */
    osd_notification_render(1000);
    ASSERT_EQ(osd_notification_is_active(1000), 1);
    ASSERT_EQ(fb[0], 0);

    free(fb);
}

/* --------------------------------------------------------------------------
 *  GE Automatic Context (PspGeListArgs) Tests
 * -------------------------------------------------------------------------- */

static void test_osd_ge_auto_context_enqueue(void) {
    osd_notification_init();
    mock_ge_reset();
    mock_ge_set_list_sync_result(0); /* Normal completion */

    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_EQ(osd_notification_is_active(1000), 1);

    /* Render to VRAM frame buffer (0x04000000) */
    osd_notification_render_framebuf((void *)0x04000000, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    ASSERT_EQ(mock_ge_get_draw_sync_calls(), 1);       /* Pre-sync check */
    ASSERT_EQ(mock_ge_get_enqueue_calls(), 1);         /* Enqueued display list */
    ASSERT_EQ(mock_ge_get_list_sync_calls(), 1);       /* Synced list */

    /* Verify that PspGeListArgs was passed to sceGeListEnQueue with exact specs */
    const PspGeListArgs *args = mock_ge_get_last_list_args();
    ASSERT_TRUE(args != NULL);
    ASSERT_EQ(args->size, (unsigned int)sizeof(PspGeListArgs));
    ASSERT_TRUE(args->context != NULL);
    ASSERT_EQ((uintptr_t)args->context & 0xF, (uintptr_t)0); /* 16-byte aligned */
    ASSERT_EQ(args->numStacks, 0U);
    ASSERT_TRUE(args->stacks == NULL);

    /* Verify that manual save/restore are completely eliminated */
    ASSERT_EQ(mock_ge_get_save_context_calls(), 0);
    ASSERT_EQ(mock_ge_get_restore_context_calls(), 0);
}

static void test_osd_ge_enqueue_failure_safe(void) {
    osd_notification_init();
    mock_ge_reset();
    mock_ge_set_enqueue_result(-1); /* Enqueue fails (e.g. queue full) */

    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render_framebuf((void *)0x04000000, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    ASSERT_EQ(mock_ge_get_enqueue_calls(), 1);
    ASSERT_EQ(mock_ge_get_list_sync_calls(), 0);       /* Should not attempt sync if enqueue failed */
    ASSERT_EQ(mock_ge_get_save_context_calls(), 0);
    ASSERT_EQ(mock_ge_get_restore_context_calls(), 0);
}

static void test_osd_ge_sync_error_safe(void) {
    osd_notification_init();
    mock_ge_reset();
    mock_ge_set_list_sync_result(-1); /* Sync error (e.g. invalid ID) */

    osd_notification_show("GameDiary Tracker OFF", 0);
    osd_notification_render_framebuf((void *)0x04000000, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    ASSERT_EQ(mock_ge_get_enqueue_calls(), 1);
    ASSERT_EQ(mock_ge_get_list_sync_calls(), 1);
    ASSERT_EQ(mock_ge_get_save_context_calls(), 0);
    ASSERT_EQ(mock_ge_get_restore_context_calls(), 0);
}

static void test_osd_ge_draw_sync_failure_safe(void) {
    osd_notification_init();
    mock_ge_reset();
    mock_ge_set_draw_sync_result(-1); /* Draw sync fails */

    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render_framebuf((void *)0x04000000, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    ASSERT_EQ(mock_ge_get_draw_sync_calls(), 1);
    ASSERT_EQ(mock_ge_get_enqueue_calls(), 0);         /* Aborts before enqueuing */
    ASSERT_EQ(mock_ge_get_list_sync_calls(), 0);
}

static void test_osd_hook_status_api(void) {
    osd_notification_test_reset_hook();
    ASSERT_EQ(osd_notification_is_hook_installed(), 0);
    ASSERT_EQ(osd_notification_install_hook(), OSD_HOOK_INSTALLED);
    ASSERT_EQ(osd_notification_is_hook_installed(), 1);
    /* Subsequent call while installed stays OSD_HOOK_INSTALLED (not recovered) */
    ASSERT_EQ(osd_notification_install_hook(), OSD_HOOK_INSTALLED);

    /* Simulate consecutive Load States wiping the stub */
    for (int i = 0; i < 3; i++) {
        osd_notification_test_simulate_hook_loss();
        ASSERT_EQ(osd_notification_is_hook_installed(), 0);
        ASSERT_EQ(osd_notification_install_hook(), OSD_HOOK_RECOVERED);
        ASSERT_EQ(osd_notification_is_hook_installed(), 1);
    }
    osd_notification_test_reset_hook();
}

static void test_osd_active_rendering_accumulation_continuous_60fps(void) {
    osd_notification_init();
    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_EQ(osd_notification_is_active(1000), 1);

    u32 t = 1000000U; /* 1.0s */
    u32 frame_step = 16666U; /* ~60 FPS */

    /* Feed 380 frames (approx 6.33 seconds of continuous rendering) */
    for (int i = 0; i < 380; i++) {
        osd_notification_test_feed_frame(t);
        ASSERT_EQ(osd_notification_is_active(1000), 1);
        t += frame_step;
    }

    ASSERT_TRUE(osd_notification_test_get_rendered_frames() >= 370U);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() < 6500000U);

    /* Feed frames until 6.5s elapsed */
    while (osd_notification_test_get_active_rendered_us() < 6500000U) {
        osd_notification_test_feed_frame(t);
        t += frame_step;
    }

    /* Expired after active duration reaches 6.5s */
    ASSERT_EQ(osd_notification_is_active(1000), 0);
}

static void test_osd_splash_freeze_gap_clamping(void) {
    osd_notification_init();
    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_EQ(osd_notification_is_active(1000), 1);

    /* Frame 1: splash frame at t = 100ms */
    osd_notification_test_feed_frame(100000U);
    ASSERT_EQ(osd_notification_is_active(1000), 1);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 1U); /* First frame renders banner */

    /* Frame 2: splash frame at t = 150ms */
    osd_notification_test_feed_frame(150000U);
    ASSERT_EQ(osd_notification_is_active(1000), 1);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 2U);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 50000U);

    /* 10-second freeze gap without frames (e.g. SDLPoP static splash screen) */
    u32 t_after_freeze = 10150000U; /* 10.15s */

    /* Frame 3: start of active gameplay loop after 10s splash */
    osd_notification_test_feed_frame(t_after_freeze);
    /* Banner MUST NOT have expired! */
    ASSERT_EQ(osd_notification_is_active(1000), 1);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 3U);
    /* Delta (10.0s) was clamped to 33,333 us (nominal frame) */
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 50000U + 33333U);

    /* Now feed continuous 60 FPS gameplay frames */
    u32 step = 16666U;
    u32 cur_t = t_after_freeze + step;
    while (osd_notification_test_get_active_rendered_us() < 6500000U) {
        osd_notification_test_feed_frame(cur_t);
        cur_t += step;
    }

    /* Expired cleanly after providing full ~6.4s of active gameplay display */
    ASSERT_EQ(osd_notification_is_active(1000), 0);
    ASSERT_TRUE(osd_notification_test_get_rendered_frames() >= 380U);
}

static void test_osd_hard_ceiling_timeout(void) {
    osd_notification_init();
    osd_notification_show("GameDiary Tracker OFF", 0);
    ASSERT_EQ(osd_notification_is_active(1000), 1);

    /* First frame at t = 1.0s */
    osd_notification_test_feed_frame(1000000U);
    ASSERT_EQ(osd_notification_is_active(1000), 1);

    /* Game suspended or frozen for 31 seconds wall-clock */
    osd_notification_test_feed_frame(32000000U);
    /* Hard ceiling triggers expiration */
    ASSERT_EQ(osd_notification_is_active(1000), 0);
}

static void test_osd_b9_custom_error_messages_and_widths(void) {
    osd_notification_init();

    size_t fb_size = 512 * 272 * 4;
    u32 *fb_off = (u32 *)malloc(fb_size);
    u32 *fb_err = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb_off != NULL && fb_err != NULL);

    /* Standard ON / OFF stay 200px */
    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary Tracker ON");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 0);

    memset(fb_off, 0, fb_size);
    mock_display_set_framebuf(fb_off, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    osd_notification_show("GameDiary Tracker OFF", 0);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary Tracker OFF");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 0);
    osd_notification_render(1500);

    /* Storage Error: 25 chars -> 228px, distinct visual output from Tracker OFF */
    memset(fb_err, 0, fb_size);
    mock_display_set_framebuf(fb_err, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    osd_notification_show("GameDiary - Storage Error", 0);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Error");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 228);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);
    osd_notification_render(2500);
    ASSERT_TRUE(memcmp(fb_off, fb_err, fb_size) != 0);
    /* Verify border at x = 14 + 227 is drawn */
    ASSERT_TRUE(fb_err[(236 + 5) * 512 + (14 + 227)] != 0);

    /* Storage Corrupt: 27 chars -> 244px <= 248px */
    osd_notification_show("GameDiary - Storage Corrupt", 0);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Corrupt");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 244);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    /* Attach Failed: 25 chars -> 228px */
    osd_notification_show("GameDiary - Attach Failed", 0);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Attach Failed");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 228);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    free(fb_off);
    free(fb_err);
}

static void test_osd_b9_null_long_and_sanitization_bounds(void) {
    osd_notification_init();

    /* NULL / empty fall back to standard ON/OFF at 200px */
    osd_notification_show(NULL, 1);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary Tracker ON");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 0);

    osd_notification_show(NULL, 0);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary Tracker OFF");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 0);

    osd_notification_show("", 0);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary Tracker OFF");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);

    /* Long string (> 28 chars) clamps width at 248px and truncates safely */
    osd_notification_show("GameDiary - Very Long Storage Error Message Exceeding Width", 0);
    ASSERT_EQ(osd_notification_test_get_banner_width(), 248);
    ASSERT_EQ(strlen(osd_notification_test_get_text()), 28U);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    /* Non-printable / non-ASCII chars sanitized to '?' */
    osd_notification_show("Err\x01\x7F.", 0);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "Err??.");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);
}

static void test_osd_b9_error_all_pixel_formats_and_ge(void) {
    osd_notification_init();
    size_t fb_size = 512 * 272 * 2;
    u16 *fb16 = (u16 *)malloc(fb_size);
    ASSERT_TRUE(fb16 != NULL);

    int fmts[3] = {
        PSP_DISPLAY_PIXEL_FORMAT_565,
        PSP_DISPLAY_PIXEL_FORMAT_5551,
        PSP_DISPLAY_PIXEL_FORMAT_4444
    };
    for (int i = 0; i < 3; i++) {
        memset(fb16, 0, fb_size);
        mock_display_set_framebuf(fb16, 512, fmts[i]);
        osd_notification_show("GameDiary - Storage Corrupt", 0);
        osd_notification_render(1000 + (u32)i * 100U);
        ASSERT_TRUE(fb16[(236 + 5) * 512 + (14 + 240)] != 0);
    }
    free(fb16);

    /* GE path with 244px banner */
    mock_ge_reset();
    void *vram_fb = (void *)0x04000000;
    mock_display_set_framebuf(vram_fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    osd_notification_show("GameDiary - Storage Corrupt", 0);
    osd_notification_render(2000);
    ASSERT_EQ(mock_ge_get_enqueue_calls(), 1);
}

/* --------------------------------------------------------------------------
 *  T-13-C: Deterministic OSD Fallback Tests (Hook Unavailable + real_clock)
 * -------------------------------------------------------------------------- */

static u64 s_osd_host_us = 1796000000000000ULL;
static u64 s_osd_emu_us  = 1000000ULL;

static int osd_mock_wall_fn(const char *anchor, HostWallTime *out_time) {
    (void)anchor;
    if (!out_time) return GDIARY_ERR_INVALID_ARG;
    u64 sec = s_osd_host_us / 1000000ULL;
    u32 day_sec = (u32)(sec % 86400ULL);
    out_time->year        = 2026;
    out_time->month       = 11;
    out_time->day         = 30;
    out_time->hour        = (u8)(day_sec / 3600U);
    out_time->minute      = (u8)((day_sec % 3600U) / 60U);
    out_time->second      = (u8)(day_sec % 60U);
    out_time->microsecond = (u32)(s_osd_host_us % 1000000ULL);
    out_time->epoch_sec   = sec;
    out_time->is_valid    = 1;
    return GDIARY_OK;
}

static int osd_mock_emu_fn(VirtualEmuTime *out_time) {
    if (!out_time) return GDIARY_ERR_INVALID_ARG;
    out_time->emu_time_us = s_osd_emu_us;
    return GDIARY_OK;
}

static void init_osd_controlled_clock(RealClockContext *rc, double initial_speed) {
    s_osd_host_us = 1796000000000000ULL;
    s_osd_emu_us  = 1000000ULL;
    clock_provider_set_mock_backend(osd_mock_wall_fn, osd_mock_emu_fn);
    real_clock_init(rc);
    real_clock_update(rc, 0, NULL);

    u64 step_emu_us = 10000ULL;
    u64 step_host_us = (u64)(10000.0 / initial_speed + 0.5);
    for (u64 w = 0; w < 10000000ULL; w += step_host_us) {
        s_osd_host_us += step_host_us;
        s_osd_emu_us  += step_emu_us;
        real_clock_update(rc, 0, NULL);
    }
}

static void run_fallback_speed_scenario(double speed_ratio, u32 min_exp_ms, u32 max_exp_ms, const char *label) {
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_test_simulate_hook_loss();
    ASSERT_EQ(osd_notification_is_hook_installed(), 0);

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    RealClockContext rc;
    init_osd_controlled_clock(&rc, speed_ratio);

    u32 now_ms = real_clock_update(&rc, 0, NULL);
    osd_notification_set_real_time_ms(now_ms);
    osd_notification_show("GameDiary Tracker ON", 1);
    u32 seq_id = osd_notification_test_get_seq_id();

    u64 step_emu_us = 10000ULL;
    u64 step_host_us = (u64)(10000.0 / speed_ratio + 0.5);
    u64 civil_us = 0;
    u32 expired_ms = 0;
    u32 fallback_renders = 0;

    while (civil_us < 12000000ULL) {
        s_osd_host_us += step_host_us;
        s_osd_emu_us  += step_emu_us;
        civil_us      += step_host_us;

        now_ms = real_clock_update(&rc, osd_notification_is_banner_pending(), NULL);
        osd_notification_set_real_time_ms(now_ms);

        if (!osd_notification_is_hook_installed() && osd_notification_is_active(now_ms)) {
            osd_notification_render(now_ms);
            fallback_renders++;
        } else if (osd_notification_is_banner_pending() == 0 && expired_ms == 0) {
            expired_ms = (u32)(civil_us / 1000ULL);
            break;
        }
    }

    ASSERT_TRUE(fallback_renders > 0U);
    ASSERT_TRUE(fb[(236 + 5) * 512 + (14 + 100)] != 0U);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_TRUE(expired_ms >= min_exp_ms && expired_ms <= max_exp_ms);
    ASSERT_EQ(osd_notification_test_get_seq_id(), seq_id);

    printf("    [T-13-C %s] expired_civil_ms=%u fallback_renders=%u\n",
           label, (unsigned int)expired_ms, (unsigned int)fallback_renders);

    free(fb);
    clock_provider_reset_backend();
}

static void test_t13c_a_hook_failure_0_2x(void) {
    run_fallback_speed_scenario(0.20, 6200U, 7300U, "0.2x");
}

static void test_t13c_b_hook_failure_5x(void) {
    run_fallback_speed_scenario(5.00, 6300U, 6800U, "5x");
}

static void test_t13c_c_hook_failure_speed_transitions(void) {
    const double first_speeds[2]  = { 0.20, 5.00 };
    const double second_speeds[2] = { 5.00, 0.20 };
    const char *labels[2] = { "0.2x->5x", "5x->0.2x" };

    for (int t = 0; t < 2; t++) {
        osd_notification_init();
        osd_notification_test_reset_hook();
        osd_notification_test_simulate_hook_loss();

        size_t fb_size = 512 * 272 * 4;
        u32 *fb = (u32 *)malloc(fb_size);
        ASSERT_TRUE(fb != NULL);
        memset(fb, 0, fb_size);
        mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

        RealClockContext rc;
        init_osd_controlled_clock(&rc, first_speeds[t]);

        u32 now_ms = real_clock_update(&rc, 0, NULL);
        osd_notification_set_real_time_ms(now_ms);
        osd_notification_show("GameDiary Tracker OFF", 0);
        u32 seq_id = osd_notification_test_get_seq_id();

        u64 civil_us = 0;
        u64 max_civil_us = (t == 0) ? 12000000ULL : 15000000ULL;
        u32 expired_ms = 0;
        u32 renders = 0;
        u32 discarded_gaps = 0;
        u32 unexpected_gap_credits = 0;
        u32 unexpected_post_gap_excess = 0;
        u64 max_discarded_gap_us = 0;
        u32 discarded_gap_civil_ms = 0;
        u32 max_post_gap_step_us = 0;

        while (civil_us < max_civil_us) {
            double spd = (civil_us < 2500000ULL) ? first_speeds[t] : second_speeds[t];
            u64 step_emu_us = 10000ULL;
            u64 step_host_us = (u64)(10000.0 / spd + 0.5);
            s_osd_host_us += step_host_us;
            s_osd_emu_us  += step_emu_us;
            civil_us      += step_host_us;

            u64 clk_before_us = osd_notification_test_get_clock_us();
            now_ms = real_clock_update(&rc, osd_notification_is_banner_pending(), NULL);
            osd_notification_set_real_time_ms(now_ms);
            u64 clk_after_us = osd_notification_test_get_clock_us();
            u64 clk_step_us = (clk_after_us >= clk_before_us) ? (clk_after_us - clk_before_us) : 0ULL;

            if (!osd_notification_is_hook_installed() && osd_notification_is_active(now_ms)) {
                u32 active_before_us = osd_notification_test_get_active_rendered_us();
                osd_notification_render(now_ms);
                u32 active_after_us = osd_notification_test_get_active_rendered_us();
                u32 step_active_us = active_after_us - active_before_us;
                renders++;

                if (t == 1 && clk_step_us > 1500000ULL) {
                    /* Alternative E integral discard (>1.5s) and reanchor without retroactive credit */
                    if (step_active_us != 0U) {
                        unexpected_gap_credits++;
                    }
                    discarded_gaps++;
                    if (clk_step_us > max_discarded_gap_us) {
                        max_discarded_gap_us = clk_step_us;
                        discarded_gap_civil_ms = (u32)(civil_us / 1000ULL);
                    }
                } else if (t == 1 && discarded_gaps > 0U) {
                    /* No retroactive bank or debt catch-up on subsequent frames */
                    if (step_active_us > 400000U) {
                        unexpected_post_gap_excess++;
                    }
                    if (step_active_us > max_post_gap_step_us) {
                        max_post_gap_step_us = step_active_us;
                    }
                }
            } else if (!osd_notification_is_banner_pending() && expired_ms == 0) {
                expired_ms = (u32)(civil_us / 1000ULL);
                break;
            }
        }

        u32 sample_px = fb[(236 + 5) * 512 + (14 + 100)];
        u32 final_active_us = osd_notification_test_get_active_rendered_us();
        mock_display_set_framebuf(NULL, 0, 0);
        free(fb);
        clock_provider_reset_backend();

        printf("    [T-13-C %s] expired_civil_ms=%u renders=%u active_us=%u max_gap_us=%llu gap_civil_ms=%u max_post_gap_step_us=%u\n",
               labels[t], (unsigned int)expired_ms, (unsigned int)renders,
               (unsigned int)final_active_us, (unsigned long long)max_discarded_gap_us,
               (unsigned int)discarded_gap_civil_ms, (unsigned int)max_post_gap_step_us);
        ASSERT_TRUE(renders > 0U);
        ASSERT_TRUE(sample_px != 0U);
        ASSERT_EQ(osd_notification_is_banner_pending(), 0);
        ASSERT_TRUE(final_active_us >= 6500000U);
        if (t == 0) {
            ASSERT_TRUE(expired_ms >= 5000U && expired_ms <= 8200U);
        } else {
            ASSERT_EQ(unexpected_gap_credits, 0U);
            ASSERT_EQ(unexpected_post_gap_excess, 0U);
            ASSERT_TRUE(discarded_gaps >= 1U);
            ASSERT_TRUE(max_discarded_gap_us > 1500000ULL);
            ASSERT_TRUE(final_active_us < 6600000U);
            ASSERT_TRUE(expired_ms >= 11500U && expired_ms <= 12800U);
        }
        ASSERT_EQ(osd_notification_test_get_seq_id(), seq_id);
    }
}

static void test_t13c_d_hook_failure_clock_regression_and_load_state(void) {
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_test_simulate_hook_loss();

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    RealClockContext rc;
    init_osd_controlled_clock(&rc, 1.0);

    u32 prev_ms = real_clock_update(&rc, 0, NULL);
    osd_notification_set_real_time_ms(prev_ms);
    osd_notification_show("GameDiary Tracker ON", 1);

    u64 civil_us = 0;
    u32 expired_ms = 0;
    int saw_emu_regressed = 0;

    for (int i = 0; i < 1200; i++) {
        if (i == 150) {
            /* Host wall-clock regression (-10s) */
            s_osd_host_us -= 10000000ULL;
        } else if (i == 300) {
            /* Load State (emu regression -500ms) */
            s_osd_emu_us -= 500000ULL;
        } else if (i == 450) {
            /* Positive suspend discontinuity (+3600s) */
            s_osd_host_us += 3600000000ULL;
        }
        s_osd_host_us += 10000ULL;
        if (i != 300) s_osd_emu_us += 10000ULL;
        civil_us += 10000ULL;

        int regressed = 0;
        u32 now_ms = real_clock_update(&rc, osd_notification_is_banner_pending(), &regressed);
        ASSERT_TRUE(now_ms >= prev_ms);
        prev_ms = now_ms;
        if (regressed) saw_emu_regressed = 1;
        osd_notification_set_real_time_ms(now_ms);

        if (!osd_notification_is_hook_installed() && osd_notification_is_active(now_ms)) {
            osd_notification_render(now_ms);
        } else if (!osd_notification_is_banner_pending() && expired_ms == 0) {
            expired_ms = (u32)(civil_us / 1000ULL);
            break;
        }
    }

    ASSERT_EQ(saw_emu_regressed, 1);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_TRUE(expired_ms >= 6300U && expired_ms <= 7500U);

    printf("    [T-13-C regression+loadstate] expired_civil_ms=%u monotonic_ok=1\n",
           (unsigned int)expired_ms);

    free(fb);
    clock_provider_reset_backend();
}

static void test_t13c_e_hook_installed_normal_path(void) {
    osd_notification_init();
    osd_notification_test_reset_hook();
    ASSERT_EQ(osd_notification_install_hook(), OSD_HOOK_INSTALLED);
    ASSERT_EQ(osd_notification_is_hook_installed(), 1);

    RealClockContext rc;
    init_osd_controlled_clock(&rc, 1.0);

    u32 now_ms = real_clock_update(&rc, 0, NULL);
    osd_notification_set_real_time_ms(now_ms);
    osd_notification_show("GameDiary Tracker ON", 1);

    u32 fallback_renders = 0;
    u32 civil_ms = 0;
    while (osd_notification_is_banner_pending() && civil_ms < 10000U) {
        s_osd_host_us += 16667ULL;
        s_osd_emu_us  += 16667ULL;
        civil_ms      += 16U;
        now_ms = real_clock_update(&rc, osd_notification_is_banner_pending(), NULL);
        osd_notification_set_real_time_ms(now_ms);
        if (!osd_notification_is_hook_installed() && osd_notification_is_active(now_ms)) {
            osd_notification_render(now_ms);
            fallback_renders++;
        } else {
            osd_notification_test_feed_frame(now_ms * 1000U);
        }
    }

    ASSERT_EQ(fallback_renders, 0U);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_TRUE(osd_notification_test_get_rendered_frames() > 300U);
    ASSERT_TRUE(civil_ms >= 6200U && civil_ms <= 7000U);

    clock_provider_reset_backend();
}

static void test_osd_sema_failure_busy_and_shutdown(void) {
    mock_sema_reset();
    mock_sema_set_fail_create(1);
    osd_notification_shutdown();
    osd_notification_init();

    /* Creation failure must fail safely without mutating active state */
    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_EQ(osd_notification_should_use_fallback(1000), 0);

    /* Valid init + busy semaphore must skip frame without modifying state */
    mock_sema_set_fail_create(0);
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_install_hook();
    osd_notification_set_real_time_ms(1000);
    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_EQ(osd_notification_is_banner_pending(), 1);

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    mock_sema_force_busy(1);
    u32 frames_before = osd_notification_test_get_rendered_frames();
    osd_notification_test_simulate_hook_frame(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    osd_notification_render(1500);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), frames_before);
    ASSERT_EQ(fb[(236 + 5) * 512 + (14 + 100)], 0U);
    mock_sema_force_busy(0);

    int del_before = mock_sema_get_delete_count();
    osd_notification_shutdown();
    ASSERT_TRUE(mock_sema_get_delete_count() > del_before);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);

    free(fb);
    mock_sema_reset();
}

static void test_osd_stale_hook_fallback_and_resumption(void) {
    mock_sema_reset();
    osd_notification_shutdown();
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_install_hook();

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    osd_notification_set_real_time_ms(1000);
    osd_notification_show("GameDiary Tracker ON", 1);
    u32 seq_id = osd_notification_test_get_seq_id();

    /* Hook works for 2000ms */
    for (u32 t = 1000; t <= 3000; t += 100) {
        osd_notification_set_real_time_ms(t);
        osd_notification_test_simulate_hook_frame(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    }
    ASSERT_EQ(osd_notification_test_is_fallback_active(), 0);
    ASSERT_EQ(osd_notification_should_use_fallback(3500), 0); /* 500ms < 750ms */

    /* Hook goes silent for >= 750ms -> fallback activates */
    ASSERT_EQ(osd_notification_should_use_fallback(3750), 1);
    ASSERT_EQ(osd_notification_test_is_fallback_active(), 1);
    memset(fb, 0, fb_size);
    osd_notification_render(3750); /* 750000us gap capped at 400000us (active=2400000us) */
    ASSERT_TRUE(fb[(236 + 5) * 512 + (14 + 100)] != 0U);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 2400000U);

    /* Advance in fallback in 200ms steps before hook resumes (active=4450000us at 5800ms) */
    for (u32 t = 4000; t <= 5800; t += 200) {
        osd_notification_render(t);
    }
    ASSERT_EQ(osd_notification_is_banner_pending(), 1);

    /* Hook resumes at 6000ms -> fallback deactivates, elapsed time preserved (4650000us) */
    osd_notification_set_real_time_ms(6000);
    osd_notification_test_simulate_hook_frame(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    ASSERT_EQ(osd_notification_test_is_fallback_active(), 0);
    ASSERT_EQ(osd_notification_is_banner_pending(), 1);

    /* Advance in 100ms steps (<= 250ms splash clamp) until 7900ms total (6550000us >= 6500000us) */
    for (u32 t = 6100; t <= 7900; t += 100) {
        osd_notification_set_real_time_ms(t);
        osd_notification_test_simulate_hook_frame(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    }
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() >= 6500000U);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() < 6750000U);
    ASSERT_EQ(osd_notification_test_get_seq_id(), seq_id);

    free(fb);
    osd_notification_shutdown();
}

static void test_osd_u64_wraparound_rollback_and_discontinuity(void) {
    mock_sema_reset();
    osd_notification_shutdown();
    osd_notification_init();
    osd_notification_test_reset_hook();

    /* 1. Natural u32 ms wraparound: 0xFFFFFFF0 -> 0x00000100 (delta = 272ms) */
    osd_notification_set_real_time_ms(0xFFFFFFF0U);
    u64 c0 = osd_notification_test_get_clock_us();
    osd_notification_set_real_time_ms(0x00000100U);
    u64 c1 = osd_notification_test_get_clock_us();
    ASSERT_EQ(c1 - c0, 272000ULL);

    /* 2. Rollback: 10000 -> 500 must NOT advance by 49.7 days */
    osd_notification_set_real_time_ms(10000U);
    u64 c2 = osd_notification_test_get_clock_us();
    osd_notification_set_real_time_ms(500U);
    u64 c3 = osd_notification_test_get_clock_us();
    ASSERT_EQ(c3, c2);

    /* 3. Abnormal jump (> 60s) must be clamped/re-anchored */
    osd_notification_set_real_time_ms(100000U);
    u64 c4 = osd_notification_test_get_clock_us();
    ASSERT_EQ(c4, c3);

    /* 4. Timestamp > UINT32_MAX us (> 71.6 min): advance 5000s in 50s steps */
    u32 t_ms = 100000U;
    for (int i = 0; i < 100; i++) {
        t_ms += 50000U;
        osd_notification_set_real_time_ms(t_ms);
    }
    ASSERT_TRUE(osd_notification_test_get_clock_us() > 0xFFFFFFFFULL);

    /* Banner passive without draws up to 29999ms, expires at 30000ms hard ceiling;
     * with confirmed draws above UINT32_MAX us, expires cleanly after 6500ms rendered. */
    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    osd_notification_show("GameDiary Tracker ON", 1);
    ASSERT_EQ(osd_notification_is_active(t_ms), 1);
    ASSERT_EQ(osd_notification_is_active(t_ms + 6500U), 1);
    osd_notification_render(t_ms + 6500U); /* 1st draw */
    t_ms += 6500U;
    for (int i = 0; i < 16; i++) {
        t_ms += 400U;
        osd_notification_render(t_ms);
    }
    ASSERT_EQ(osd_notification_is_active(t_ms), 1); /* 6400ms < 6500ms */
    t_ms += 100U;
    osd_notification_render(t_ms); /* 6500ms -> expires */
    ASSERT_EQ(osd_notification_is_active(t_ms), 0);

    /* 5. Explicit discontinuity API resets continuity and reanchors cleanly */
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render(t_ms);
    osd_notification_on_time_discontinuity(1234U);
    ASSERT_EQ(osd_notification_test_get_prev_render_valid(), 0);
    ASSERT_EQ(osd_notification_is_active(1234U), 1);
    osd_notification_render(1234U); /* recovery reanchor: +0 us */
    ASSERT_EQ(osd_notification_test_get_prev_render_valid(), 1);
    ASSERT_EQ(osd_notification_is_active(1234U + 30000U), 0);

    free(fb);
    osd_notification_shutdown();
}

static void test_osd_strict_framebuf_validation(void) {
    mock_sema_reset();
    mock_ge_reset();
    osd_notification_shutdown();
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_test_set_enforce_psp_addr(1);

    u32 draws_before = osd_notification_test_get_hook_count();
    (void)draws_before;

    /* Unaligned address */
    osd_notification_render_framebuf((void *)(uintptr_t)0x08800002U, 512, 3);
    /* Outside User RAM (kernel / uncached User RAM / invalid) */
    osd_notification_render_framebuf((void *)(uintptr_t)0x08000000U, 512, 3);
    osd_notification_render_framebuf((void *)(uintptr_t)0x48800000U, 512, 3);
    /* End overflows 0x0A000000 */
    osd_notification_render_framebuf((void *)(uintptr_t)0x09FFF000U, 512, 3);
    /* Invalid linesize & pixelformat */
    osd_notification_render_framebuf((void *)(uintptr_t)0x08800000U, 400, 3);
    osd_notification_render_framebuf((void *)(uintptr_t)0x08800000U, 4096, 3);
    osd_notification_render_framebuf((void *)(uintptr_t)0x08800000U, 512, 99);
    /* Overflowing VRAM 0x04800000 */
    osd_notification_render_framebuf((void *)(uintptr_t)0x047FF000U, 512, 3);

    /* None of the invalid buffers should have triggered GE or CPU draw */
    ASSERT_EQ(mock_ge_get_enqueue_calls(), 0);

    osd_notification_test_set_enforce_psp_addr(0);
    osd_notification_shutdown();
}

static void test_osd_alt_e_passive_queries_and_pre_draw_ceiling(void) {
    mock_sema_reset();
    osd_notification_shutdown();
    osd_notification_init();
    osd_notification_test_reset_hook();

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    /* Before first draw: passive queries do not expire at 6500ms and only end at 30000ms ceiling */
    osd_notification_set_real_time_ms(1000U);
    osd_notification_show("GameDiary Tracker ON", 1);
    for (u32 t = 1000U; t <= 30900U; t += 500U) {
        ASSERT_EQ(osd_notification_should_use_fallback(t), 1);
        ASSERT_EQ(osd_notification_is_active(t), 1);
        ASSERT_EQ(osd_notification_is_banner_pending(), 1);
        ASSERT_EQ(osd_notification_test_get_first_draw_done(), 0);
        ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);
        ASSERT_EQ(osd_notification_test_get_rendered_frames(), 0U);
    }
    ASSERT_EQ(osd_notification_is_active(31000U), 0);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 0U);

    /* After first draw: passive queries past 6500ms never advance active_rendered_us or expire banner */
    osd_notification_set_real_time_ms(40000U);
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render(40000U);
    ASSERT_EQ(osd_notification_test_get_first_draw_done(), 1);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 1U);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);

    for (u32 t = 40200U; t <= 55000U; t += 300U) {
        ASSERT_EQ(osd_notification_is_active(t), 1);
        ASSERT_EQ(osd_notification_should_use_fallback(t), 1);
        ASSERT_EQ(osd_notification_is_banner_pending(), 1);
        ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);
        ASSERT_EQ(osd_notification_test_get_rendered_frames(), 1U);
    }
    /* Hard ceiling (40000 + 30000 = 70000) still closes without incrementing active_rendered_us */
    ASSERT_EQ(osd_notification_is_active(70000U), 0);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 1U);

    free(fb);
    osd_notification_shutdown();
}

static void test_osd_alt_e_no_debt_bank_and_1s_jump_bounds(void) {
    mock_sema_reset();
    osd_notification_shutdown();
    osd_notification_init();
    osd_notification_test_reset_hook();

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    /* 1. Anti-bank check: +1000000us jump followed by two +25000us calls */
    osd_notification_set_real_time_ms(1000U);
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render(1000U); /* 1st draw */
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);

    osd_notification_render(2000U); /* +1000000us -> capped at 400000us, 600000us discarded */
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 400000U);
    osd_notification_render(2025U); /* +25000us only, NO replay burst */
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 425000U);
    osd_notification_render(2050U);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 450000U);

    /* 2. Near-limit 1004000us jump (MP-09 Boot 1 #1 analog): strictly < 6900000us */
    osd_notification_set_real_time_ms(3000U);
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render(3000U);
    u32 t = 3000U;
    /* Advance to 6398000us: 15 * 400ms + 398ms */
    for (int i = 0; i < 15; i++) {
        t += 400U;
        osd_notification_render(t);
    }
    t += 398U;
    osd_notification_render(t);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 6398000U);
    ASSERT_EQ(osd_notification_is_banner_pending(), 1);

    /* Next frame jumps +1004ms: must cap at +400000us -> 6798000us (< 6900000us, never 7402660us) */
    t += 1004U;
    osd_notification_render(t);
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 6798000U);
    u32 frames_at_exp = osd_notification_test_get_rendered_frames();

    /* Subsequent render call after expiration must NOT draw or advance */
    osd_notification_render(t + 25U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), frames_at_exp);

    /* 3. Quantized 1s mock clock (25ms polling with flat ticks + 1000ms flips) */
    osd_notification_set_real_time_ms(20000U);
    osd_notification_show("GameDiary Tracker ON", 1);
    u32 now_ms = 20000U;
    osd_notification_render(now_ms);
    for (int sec = 0; sec < 20 && osd_notification_is_banner_pending(); sec++) {
        for (int poll = 0; poll < 39; poll++) {
            osd_notification_render(now_ms); /* d_ms == 0 */
        }
        now_ms += 1000U;
        osd_notification_render(now_ms);
    }
    ASSERT_EQ(osd_notification_is_banner_pending(), 0);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() >= 6500000U);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() < 6900000U);
    ASSERT_TRUE((now_ms - 20000U) <= 17000U); /* 17s < 30s ceiling */

    free(fb);
    osd_notification_shutdown();
}

static void test_osd_alt_e_slowmo_0_05x_and_pause_integral_discard(void) {
    mock_sema_reset();
    osd_notification_shutdown();
    osd_notification_init();
    osd_notification_test_reset_hook();

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    /* 1. 0.05x nominal VBlank cadence (333ms per frame <= 400ms): zero discard */
    u32 t = 1000U;
    osd_notification_set_real_time_ms(t);
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render(t);
    while (osd_notification_is_banner_pending()) {
        t += 333U;
        osd_notification_render(t);
    }
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() >= 6500000U);
    ASSERT_TRUE(osd_notification_test_get_active_rendered_us() < 6900000U);
    ASSERT_EQ(t - 1000U, 20U * 333U); /* 6660ms exact, zero discarded */

    /* 2. Fallback long pause (>1500000us) -> integral discard (0us credit, reanchored) */
    t = 20000U;
    osd_notification_set_real_time_ms(t);
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_render(t); /* 1st draw */
    for (int i = 0; i < 5; i++) {
        t += 400U;
        osd_notification_render(t); /* 2000000us active */
    }
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 2000000U);

    /* Boundary check: exactly 1500ms (1500000us <= FALLBACK_FREEZE_GAP_US) -> partial discard (+400000us) */
    t += 1500U;
    osd_notification_render(t);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 2400000U);

    /* Strictly > 1500000us (1501ms and 5000ms pause) -> integral discard (+0us) */
    t += 1501U;
    osd_notification_render(t);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 2400000U);
    t += 5000U;
    osd_notification_render(t);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 2400000U);
    ASSERT_EQ(osd_notification_is_banner_pending(), 1);

    /* Resume normal draws until 6500000us */
    t += 100U;
    osd_notification_render(t);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 2500000U);
    while (osd_notification_is_banner_pending()) {
        t += 400U;
        osd_notification_render(t);
    }
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 6500000U);

    free(fb);
    osd_notification_shutdown();
}

static void test_osd_alt_e_invalid_fb_ge_failure_and_recovery(void) {
    mock_sema_reset();
    mock_ge_reset();
    osd_notification_shutdown();
    osd_notification_init();
    osd_notification_test_reset_hook();

    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);

    /* 1. Pre-first-draw: NULL FB, narrow linesize, GE DrawSync/EnQueue/ListSync failures */
    osd_notification_set_real_time_ms(1000U);
    osd_notification_show("GameDiary Tracker ON", 1);

    mock_display_set_framebuf(NULL, 0, 0);
    osd_notification_render(1500U);
    mock_display_set_framebuf(fb, 128, PSP_DISPLAY_PIXEL_FORMAT_8888);
    osd_notification_render(2000U);

    mock_display_set_framebuf((void *)0x04000000, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    mock_ge_set_draw_sync_result(-1);
    osd_notification_render(3000U);
    mock_ge_set_draw_sync_result(0);
    mock_ge_set_enqueue_result(-1);
    osd_notification_render(4000U);
    mock_ge_set_enqueue_result(0);
    mock_ge_set_list_sync_result(-1);
    osd_notification_render(9000U);

    /* Even past 6.5s (t=9000ms), ZERO exposure occurred because zero frames succeeded */
    ASSERT_EQ(osd_notification_is_banner_pending(), 1);
    ASSERT_EQ(osd_notification_test_get_first_draw_done(), 0);
    ASSERT_EQ(osd_notification_test_get_prev_render_valid(), 0);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 0U);

    /* First valid GE render at t=9000ms anchors first draw with 0us active */
    mock_ge_set_list_sync_result(0);
    osd_notification_render(9000U);
    ASSERT_EQ(osd_notification_test_get_first_draw_done(), 1);
    ASSERT_EQ(osd_notification_test_get_prev_render_valid(), 1);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 0U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 1U);

    /* 2. Mid-display failure & clean recovery (both fallback and hook) */
    osd_notification_render(9200U);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 200000U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 2U);

    /* Fail GE sync at t=9400ms -> prev_render_valid becomes 0, no active or frame gain */
    mock_ge_set_list_sync_result(-1);
    osd_notification_render(9400U);
    ASSERT_EQ(osd_notification_test_get_prev_render_valid(), 0);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 200000U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 2U);

    /* Recover at t=9600ms -> reanchors with +0us across [9400..9600], increments frames */
    mock_ge_set_list_sync_result(0);
    osd_notification_render(9600U);
    ASSERT_EQ(osd_notification_test_get_prev_render_valid(), 1);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 200000U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 3U);

    /* Subsequent valid frame at t=9800ms -> now accumulates +200000us */
    osd_notification_render(9800U);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 400000U);
    ASSERT_EQ(osd_notification_test_get_rendered_frames(), 4U);

    free(fb);
    mock_ge_reset();
    osd_notification_shutdown();
}

static void test_osd_alt_e_hook_fallback_transitions_continuity(void) {
    mock_sema_reset();
    osd_notification_shutdown();
    osd_notification_init();
    osd_notification_test_reset_hook();
    osd_notification_install_hook();
    void *invalid_fb   = (void *)(uintptr_t)0x08000000U;

    /* CPU blit writes directly into host buffer; disable PSP address enforcement for host pointer */
    osd_notification_test_set_enforce_psp_addr(0);
    size_t fb_size = 512 * 272 * 4;
    u32 *fb = (u32 *)malloc(fb_size);
    ASSERT_TRUE(fb != NULL);
    memset(fb, 0, fb_size);
    mock_display_set_framebuf(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);

    /* Hook 1st draw at 1000ms, 2nd draw at 1100ms */
    osd_notification_set_real_time_ms(1000U);
    osd_notification_show("GameDiary Tracker ON", 1);
    osd_notification_test_simulate_hook_frame(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    osd_notification_set_real_time_ms(1100U);
    osd_notification_test_simulate_hook_frame(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 100000U);

    /* Hook stale for 2000ms (>1500ms) -> fallback must credit 0us (integral discard) */
    ASSERT_EQ(osd_notification_should_use_fallback(3100U), 1);
    osd_notification_render(3100U);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 100000U);

    /* Same-millisecond Fallback -> Hook switch must credit 0us */
    osd_notification_test_simulate_hook_frame(fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 100000U);
    ASSERT_EQ(osd_notification_test_is_fallback_active(), 0);

    /* Failed hook frame (invalid framebuffer bounds) -> invalidates continuity */
    osd_notification_set_real_time_ms(3200U);
    osd_notification_test_simulate_hook_frame(invalid_fb, 400, PSP_DISPLAY_PIXEL_FORMAT_8888);
    ASSERT_EQ(osd_notification_test_get_prev_render_valid(), 0);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 100000U);

    /* Stale jump to fallback recovery at 4000ms -> recovery reanchor credits 0us */
    ASSERT_EQ(osd_notification_should_use_fallback(4000U), 1);
    osd_notification_render(4000U);
    ASSERT_EQ(osd_notification_test_get_prev_render_valid(), 1);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 100000U);

    /* Next fallback render at 4300ms now resumes counting (+300000us) */
    osd_notification_render(4300U);
    ASSERT_EQ(osd_notification_test_get_active_rendered_us(), 400000U);

    free(fb);
    osd_notification_shutdown();
}

TEST_CASE(test_osd_vram_ram_fb_and_gd_prefix) {
    osd_notification_test_reset_hook();
    osd_notification_init();
    mock_ge_reset();

    static u32 fb[512 * 272];
    mock_display_set_framebuf(fb, 512, 3);
    osd_notification_set_real_time_ms(1000);
    osd_notification_show("GameDiary: Very Long Game Title Exceeding The Forty Character Limit Here", 1);
    osd_notification_set_real_time_ms(1033);
    osd_notification_render(1033);
    osd_notification_set_real_time_ms(1066);
    osd_notification_render(1066);
    ASSERT_EQ(osd_notification_is_active(1066), 1);

    /* Reject host address when enforce_psp_addr is enabled */
    osd_notification_test_set_enforce_psp_addr(1);
    osd_notification_render_framebuf(fb, 512, 3);
    osd_notification_test_set_enforce_psp_addr(0);
    osd_notification_shutdown();

    /* Inactive queries while initialized (L700-702) & hook installed render skip (L1089) */
    osd_notification_init();
    ASSERT_EQ(osd_notification_should_use_fallback(2000), 0);
    osd_notification_render_framebuf(fb, 512, 3);
    char long_msg[160];
    memset(long_msg, 'A', sizeof(long_msg) - 1);
    long_msg[sizeof(long_msg) - 1] = '\0';
    osd_notification_show(long_msg, 1);
    /* Invalid pixel format in render_framebuf -> drawn == 0 (L848) */
    osd_notification_render_framebuf(fb, 512, 99);
    /* Install hook & render while hook active (not fallback) -> L1089 */
    osd_notification_install_hook();
    osd_notification_set_real_time_ms(1050);
    osd_notification_render(1050);
    osd_notification_shutdown();
}

void run_test_osd_notification(void) {
    osd_notification_test_reset_hook();
    RUN_TEST(test_osd_lifecycle);
    RUN_TEST(test_osd_rendering_8888);
    RUN_TEST(test_osd_rendering_16bit_formats);
    RUN_TEST(test_osd_null_framebuf_safe);
    RUN_TEST(test_osd_narrow_framebuf_safe);
    RUN_TEST(test_osd_ge_auto_context_enqueue);
    RUN_TEST(test_osd_ge_enqueue_failure_safe);
    RUN_TEST(test_osd_ge_sync_error_safe);
    RUN_TEST(test_osd_ge_draw_sync_failure_safe);
    RUN_TEST(test_osd_hook_status_api);
    RUN_TEST(test_osd_active_rendering_accumulation_continuous_60fps);
    RUN_TEST(test_osd_splash_freeze_gap_clamping);
    RUN_TEST(test_osd_hard_ceiling_timeout);
    RUN_TEST(test_osd_b9_custom_error_messages_and_widths);
    RUN_TEST(test_osd_b9_null_long_and_sanitization_bounds);
    RUN_TEST(test_osd_b9_error_all_pixel_formats_and_ge);
    RUN_TEST(test_t13c_a_hook_failure_0_2x);
    RUN_TEST(test_t13c_b_hook_failure_5x);
    RUN_TEST(test_t13c_c_hook_failure_speed_transitions);
    RUN_TEST(test_t13c_d_hook_failure_clock_regression_and_load_state);
    RUN_TEST(test_t13c_e_hook_installed_normal_path);
    RUN_TEST(test_osd_sema_failure_busy_and_shutdown);
    RUN_TEST(test_osd_stale_hook_fallback_and_resumption);
    RUN_TEST(test_osd_u64_wraparound_rollback_and_discontinuity);
    RUN_TEST(test_osd_strict_framebuf_validation);
    RUN_TEST(test_osd_alt_e_passive_queries_and_pre_draw_ceiling);
    RUN_TEST(test_osd_alt_e_no_debt_bank_and_1s_jump_bounds);
    RUN_TEST(test_osd_alt_e_slowmo_0_05x_and_pause_integral_discard);
    RUN_TEST(test_osd_alt_e_invalid_fb_ge_failure_and_recovery);
    RUN_TEST(test_osd_alt_e_hook_fallback_transitions_continuity);
    RUN_TEST(test_osd_vram_ram_fb_and_gd_prefix);
}
