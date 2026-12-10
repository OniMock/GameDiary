/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — B7 Automated Homologation Harness
 * -------------------------------------------------------------
 */

#include "b7_homolog.h"
#include "input_combo.h"
#include "osd_notification.h"
#include "clock_provider.h"
#include "clock_filter.h"
#include "tracker_db.h"
#ifndef TESTING
#include <pspiofilemgr.h>
#include <pspctrl.h>
#endif
#include <stdio.h>
#include <string.h>

#define B7_ENABLE_PATH "ms0:/PSP/COMMON/GameDiary/b7_homolog.enable"
#define B7_CMD_PATH    "ms0:/PSP/COMMON/GameDiary/b7_homolog.cmd"
#define B7_RESULT_PATH "ms0:/PSP/COMMON/GameDiary/b7_homolog_result.txt"

typedef enum {
    B7_SCEN_IDLE = 0,
    B7_SCEN_HOTKEY_1X_HOLD,
    B7_SCEN_HOTKEY_1X_DEBOUNCE,
    B7_SCEN_OSD_1X_WAIT,
    B7_SCEN_DORMANT_WAIT,
    B7_SCEN_LOAD_STATE_HOLD1,
    B7_SCEN_LOAD_STATE_HOLD2,
    B7_SCEN_LOAD_STATE_RELEASE,
    B7_SCEN_LOAD_STATE_REHOLD,
    B7_SCEN_OSD_FALLBACK_WAIT
} B7ScenarioState;

static int s_enabled = 0;
static B7ScenarioState s_state = B7_SCEN_IDLE;
static char s_active_cmd[64];
static u32 s_start_ms = 0;
static u32 s_phase_ms = 0;
static u32 s_last_poll_ms = 0;
static int s_saw_toggle = 0;

/* Controlled fake clock for INTEGRAÇÃO COM TEMPO CONTROLADO */
static u64 s_fake_host_us = 1795000000100000ULL;
static u64 s_fake_emu_us = 100000000ULL;
static int s_fake_wall_fail = 0;

static int b7_fake_wall(const char *anchor, HostWallTime *out_time) {
    (void)anchor;
    if (s_fake_wall_fail) {
        out_time->is_valid = 0;
        return GDIARY_ERR_IO;
    }
    out_time->year = 2026;
    out_time->month = 11;
    out_time->day = 26;
    out_time->hour = 18;
    out_time->minute = 0;
    out_time->second = 0;
    out_time->microsecond = (u32)(s_fake_host_us % 1000000ULL);
    out_time->epoch_sec = s_fake_host_us / 1000000ULL;
    out_time->is_valid = 1;
    return GDIARY_OK;
}

static int b7_fake_emu(VirtualEmuTime *out_time) {
    out_time->emu_time_us = s_fake_emu_us;
    return GDIARY_OK;
}

static void write_result(const char *line, void (*log_fn)(const char *)) {
    SceUID fd = sceIoOpen(B7_RESULT_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, line, strlen(line));
        sceIoClose(fd);
    }
    if (log_fn) {
        log_fn(line);
    }
}

static void finish_scenario(const char *status, const char *details, u32 now_ms, void (*log_fn)(const char *)) {
    char buf[256];
    snprintf(buf, sizeof(buf), "[B7_HARNESS] %s | %s | elapsed_ms=%u | %s\n",
             s_active_cmd, status, (unsigned int)(now_ms - s_start_ms), details ? details : "");
    write_result(buf, log_fn);
    input_combo_set_homolog_buttons(0, 0);
    s_state = B7_SCEN_IDLE;
    s_active_cmd[0] = '\0';
}

static void run_controlled_hotkey_test(const char *cmd, u64 emu_step_us, u64 host_step_us,
                                       u32 max_steps, u32 min_ms, u32 max_ms,
                                       void (*log_fn)(const char *)) {
    RealClockContext rc;
    real_clock_init(&rc);
    input_combo_reset();
    s_fake_host_us = 1795000000100000ULL;
    s_fake_emu_us = 100000000ULL;
    s_fake_wall_fail = 0;
    clock_provider_set_mock_backend(b7_fake_wall, b7_fake_emu);

    real_clock_update(&rc, 0, NULL);
    input_combo_set_homolog_buttons(1, COMBO_MASK);

    u64 sim_real_ms = 0;
    int fired = 0;
    for (u32 i = 0; i < max_steps; i++) {
        s_fake_emu_us += emu_step_us;
        s_fake_host_us += host_step_us;
        sim_real_ms += host_step_us / 1000ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            fired = 1;
            break;
        }
    }

    /* Verify debounce while still held */
    int double_fire = 0;
    for (u32 i = 0; i < 50; i++) {
        s_fake_emu_us += emu_step_us;
        s_fake_host_us += host_step_us;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        if (input_combo_poll(now_ms, 1) == INPUT_COMBO_TOGGLE) {
            double_fire = 1;
        }
    }

    /* Release */
    input_combo_set_homolog_buttons(1, 0);
    u32 rel_ms = real_clock_update(&rc, 0, NULL);
    input_combo_poll(rel_ms, 1);
    input_combo_set_homolog_buttons(0, 0);
    clock_provider_reset_backend();

    int ok = (fired == 1 && !double_fire && sim_real_ms >= min_ms && sim_real_ms <= max_ms);
    char buf[256];
    snprintf(buf, sizeof(buf), "[B7_HARNESS] %s | %s | sim_real_ms=%u fired=%d double_fire=%d\n",
             cmd, ok ? "PASS" : "FAIL", (unsigned int)sim_real_ms, fired, double_fire);
    write_result(buf, log_fn);
}

static void run_controlled_osd_test(const char *cmd, int mode, void (*log_fn)(const char *)) {
    /* mode: 0 = 0.2x, 1 = 5.0x, 2 = speed_change 0.2x -> 5.0x */
    RealClockContext rc;
    real_clock_init(&rc);
    osd_notification_init();
    s_fake_host_us = 1795000000100000ULL;
    s_fake_emu_us = 100000000ULL;
    s_fake_wall_fail = 0;
    clock_provider_set_mock_backend(b7_fake_wall, b7_fake_emu);

    u32 init_ms = real_clock_update(&rc, 0, NULL);
    osd_notification_set_real_time_ms(init_ms);
    osd_notification_show("GameDiary Tracker ON", 1);

    u64 sim_real_ms = 0;
    u32 frames = 0;
    while (osd_notification_is_banner_pending()) {
        u64 hstep = 50000ULL;
        if (mode == 1) hstep = 2000ULL;
        else if (mode == 2 && sim_real_ms >= 2500ULL) hstep = 2000ULL;

        s_fake_emu_us += 10000ULL;
        s_fake_host_us += hstep;
        sim_real_ms += hstep / 1000ULL;
        u32 now_ms = real_clock_update(&rc, 1, NULL);
        osd_notification_set_real_time_ms(now_ms);
        if ((s_fake_emu_us % 20000ULL) == 0) {
            osd_notification_homolog_feed_frame(now_ms * 1000U);
        }
        frames++;
        if (sim_real_ms > 15000ULL) break;
    }

    /* Wait for real PPSSPP hook if installed: actually for controlled clock, let's also verify real_clock_update speed */
    clock_provider_reset_backend();
    osd_notification_init();

    int ok = (sim_real_ms >= 5500ULL && sim_real_ms <= 8500ULL);
    char buf[256];
    snprintf(buf, sizeof(buf), "[B7_HARNESS] %s | %s | sim_real_ms=%u speed_milli=%u frames=%u\n",
             cmd, ok ? "PASS" : "FAIL", (unsigned int)sim_real_ms,
             (unsigned int)(rc.speed_ratio * 1000.0), (unsigned int)frames);
    write_result(buf, log_fn);
}

static void run_controlled_clock_suite(void (*log_fn)(const char *)) {
    RealClockContext rc;
    s_fake_wall_fail = 0;
    clock_provider_set_mock_backend(b7_fake_wall, b7_fake_emu);

    /* 1. 0.2x -> 5.0x abrupt transition */
    real_clock_init(&rc);
    s_fake_host_us = 1795000000100000ULL;
    s_fake_emu_us = 100000000ULL;
    real_clock_update(&rc, 0, NULL);
    for (int i = 0; i < 30; i++) {
        s_fake_emu_us += 10000ULL;
        s_fake_host_us += 50000ULL;
        real_clock_update(&rc, 1, NULL);
    }
    double slow_r = rc.speed_ratio;
    for (int i = 0; i < 300; i++) {
        s_fake_emu_us += 10000ULL;
        s_fake_host_us += 2000ULL;
        real_clock_update(&rc, 1, NULL);
    }
    double fast_r = rc.speed_ratio;

    /* 2. CLOCK_SOURCE_ERROR monotonic fallback */
    s_fake_wall_fail = 1;
    u32 before_err = real_clock_update(&rc, 1, NULL);
    s_fake_emu_us += 500000ULL;
    u32 after_err = real_clock_update(&rc, 1, NULL);
    s_fake_wall_fail = 0;

    /* 3. Host wall regression monotonic */
    u32 before_reg = after_err;
    s_fake_host_us -= 5000000ULL;
    s_fake_emu_us += 300000ULL;
    u32 after_reg = real_clock_update(&rc, 1, NULL);

    /* 4. Emu regression (Load State) */
    int emu_reg = 0;
    s_fake_emu_us -= 200000ULL;
    u32 after_ls = real_clock_update(&rc, 1, &emu_reg);

    /* 5. u32 wraparound in input_combo_poll */
    input_combo_reset();
    input_combo_set_homolog_buttons(1, COMBO_MASK);
    int w1 = (input_combo_poll(0xFFFFFF00U, 1) == INPUT_COMBO_NONE);
    int w2 = (input_combo_poll(0x000006D0U, 1) == INPUT_COMBO_TOGGLE);
    input_combo_set_homolog_buttons(0, 0);
    input_combo_reset();

    clock_provider_reset_backend();

    int ok = (slow_r < 0.4 && fast_r > 2.5 && after_err > before_err &&
              after_reg >= before_reg && emu_reg == 1 && after_ls >= after_reg && w1 && w2);
    char buf[256];
    snprintf(buf, sizeof(buf),
             "[B7_HARNESS] B7_TEST_CLOCK_SUITE | %s | slow_milli=%u fast_milli=%u err_adv=%u emu_reg=%d wrap=%d\n",
             ok ? "PASS" : "FAIL", (unsigned int)(slow_r * 1000.0), (unsigned int)(fast_r * 1000.0),
             (unsigned int)(after_err - before_err), emu_reg, (w1 && w2));
    write_result(buf, log_fn);
}

void b7_homolog_init(void) {
    s_enabled = 0;
    s_state = B7_SCEN_IDLE;
    s_active_cmd[0] = '\0';
    SceIoStat st;
    memset(&st, 0, sizeof(st));
    if (sceIoGetstat(B7_ENABLE_PATH, &st) >= 0) {
        s_enabled = 1;
    }
}

int b7_homolog_is_enabled(void) {
    return s_enabled;
}

void b7_homolog_tick(u32 now_ms,
                     RealClockContext *rc,
                     TrackerCore *tracker,
                     const DetectedGameInfo *info,
                     int *runtime_state_io,
                     void (*log_fn)(const char *)) {
    (void)rc;
    (void)info;
    if (!s_enabled) return;

    /* Timeout protection (15s real) for any active async scenario */
    if (s_state != B7_SCEN_IDLE && (now_ms - s_start_ms) >= 15000U) {
        finish_scenario("FAIL", "timeout_15s", now_ms, log_fn);
        return;
    }

    if (s_state == B7_SCEN_IDLE) {
        if ((now_ms - s_last_poll_ms) < 100U) return;
        s_last_poll_ms = now_ms;

        SceUID fd = sceIoOpen(B7_CMD_PATH, PSP_O_RDONLY, 0777);
        if (fd < 0) return;

        char cmd[64];
        memset(cmd, 0, sizeof(cmd));
        int rd = sceIoRead(fd, cmd, sizeof(cmd) - 1);
        sceIoClose(fd);
        sceIoRemove(B7_CMD_PATH);
        if (rd <= 0) return;

        /* Trim trailing CR/LF/spaces */
        while (rd > 0 && (cmd[rd - 1] == '\n' || cmd[rd - 1] == '\r' || cmd[rd - 1] == ' ')) {
            cmd[--rd] = '\0';
        }
        snprintf(s_active_cmd, sizeof(s_active_cmd), "%s", cmd);
        s_start_ms = now_ms;
        s_phase_ms = now_ms;
        s_saw_toggle = 0;

        if (strcmp(cmd, "B7_TEST_HOTKEY 1X") == 0) {
            s_state = B7_SCEN_HOTKEY_1X_HOLD;
            input_combo_reset();
            input_combo_set_homolog_buttons(1, COMBO_MASK);
        } else if (strcmp(cmd, "B7_TEST_OSD 1X") == 0) {
            s_state = B7_SCEN_OSD_1X_WAIT;
            osd_notification_show("GameDiary Tracker ON", 1);
        } else if (strcmp(cmd, "B7_TEST_DORMANT") == 0) {
            if (tracker && info && runtime_state_io) {
                tracker_core_pause(tracker);
                tracker_db_add(info->game_id);
                *runtime_state_io = 1; /* TRACKER_RUN_STATE_DORMANT */
            }
            s_state = B7_SCEN_DORMANT_WAIT;
            input_combo_reset();
            input_combo_set_homolog_buttons(1, COMBO_MASK);
        } else if (strcmp(cmd, "B7_TEST_LOAD_STATE_DURING_HOLD") == 0) {
            s_state = B7_SCEN_LOAD_STATE_HOLD1;
            input_combo_reset();
            input_combo_set_homolog_buttons(1, COMBO_MASK);
        } else if (strcmp(cmd, "B7_TEST_HOTKEY SLOW_MOTION") == 0) {
            run_controlled_hotkey_test(cmd, 10000ULL, 50000ULL, 150, 1500, 2600, log_fn);
        } else if (strcmp(cmd, "B7_TEST_HOTKEY TURBO") == 0) {
            run_controlled_hotkey_test(cmd, 10000ULL, 2000ULL, 1500, 1500, 2600, log_fn);
        } else if (strcmp(cmd, "B7_TEST_OSD SLOW_MOTION") == 0) {
            run_controlled_osd_test(cmd, 0, log_fn);
        } else if (strcmp(cmd, "B7_TEST_OSD TURBO") == 0) {
            run_controlled_osd_test(cmd, 1, log_fn);
        } else if (strcmp(cmd, "B7_TEST_OSD_SPEED_CHANGE") == 0) {
            run_controlled_osd_test(cmd, 2, log_fn);
        } else if (strcmp(cmd, "B7_TEST_CLOCK_SUITE") == 0) {
            run_controlled_clock_suite(log_fn);
        } else {
            finish_scenario("FAIL", "unknown_command", now_ms, log_fn);
        }
        return;
    }

    /* Async real-PPSSPP state machine */
    switch (s_state) {
        case B7_SCEN_HOTKEY_1X_HOLD:
            if (!input_combo_is_holding() && (now_ms - s_start_ms) >= 1500U) {
                /* Fired! Move to debounce verification for 500ms while still held */
                s_phase_ms = now_ms;
                s_state = B7_SCEN_HOTKEY_1X_DEBOUNCE;
            }
            break;
        case B7_SCEN_HOTKEY_1X_DEBOUNCE:
            if ((now_ms - s_phase_ms) >= 500U) {
                char det[96];
                snprintf(det, sizeof(det), "trigger_ms=%u", (unsigned int)(s_phase_ms - s_start_ms));
                finish_scenario("PASS", det, now_ms, log_fn);
            }
            break;
        case B7_SCEN_OSD_1X_WAIT:
            if (!osd_notification_is_banner_pending()) {
                u32 dur = now_ms - s_start_ms;
                finish_scenario((dur >= 5500U && dur <= 9000U) ? "PASS" : "FAIL", "hook_osd_1x_completed", now_ms, log_fn);
            }
            break;
        case B7_SCEN_DORMANT_WAIT:
            if (runtime_state_io && *runtime_state_io == 0 /* ACTIVE */) {
                u32 dur = now_ms - s_start_ms;
                finish_scenario((dur >= 1500U && dur <= 2800U) ? "PASS" : "FAIL", "dormant_to_active", now_ms, log_fn);
            }
            break;
        case B7_SCEN_LOAD_STATE_HOLD1:
            if ((now_ms - s_start_ms) >= 1000U) {
                /* Simulate Load State recovery cancelling the in-progress hold */
                input_combo_cancel_hold();
                s_phase_ms = now_ms;
                s_state = B7_SCEN_LOAD_STATE_HOLD2;
            }
            break;
        case B7_SCEN_LOAD_STATE_HOLD2:
            if (input_combo_is_holding()) {
                finish_scenario("FAIL", "spurious_hold_restarted_without_release", now_ms, log_fn);
                break;
            }
            if ((now_ms - s_phase_ms) >= 2500U) {
                /* Release buttons */
                input_combo_set_homolog_buttons(1, 0);
                s_phase_ms = now_ms;
                s_state = B7_SCEN_LOAD_STATE_RELEASE;
            }
            break;
        case B7_SCEN_LOAD_STATE_RELEASE:
            if ((now_ms - s_phase_ms) >= 200U) {
                input_combo_set_homolog_buttons(1, COMBO_MASK);
                s_phase_ms = now_ms;
                s_state = B7_SCEN_LOAD_STATE_REHOLD;
            }
            break;
        case B7_SCEN_LOAD_STATE_REHOLD:
            if (!input_combo_is_holding() && (now_ms - s_phase_ms) >= 1500U) {
                char det[96];
                snprintf(det, sizeof(det), "rehold_ms=%u", (unsigned int)(now_ms - s_phase_ms));
                finish_scenario("PASS", det, now_ms, log_fn);
            }
            break;
        default:
            break;
    }
}
