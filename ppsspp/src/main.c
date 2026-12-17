/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Production Tracker Main Entry Point
 * -------------------------------------------------------------
 */

#ifndef TESTING
#include <pspkernel.h>
#include <pspthreadman.h>
#include <pspiofilemgr.h>
#include <pspkerror.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#else
#include "mock_pspkernel.h"
#ifndef PSP_MODULE_INFO
#define PSP_MODULE_INFO(name, attr, major, minor)
#endif
#ifndef PSP_NO_CREATE_MAIN_THREAD
#define PSP_NO_CREATE_MAIN_THREAD()
#endif
#ifndef PSP_HEAP_SIZE_KB
#define PSP_HEAP_SIZE_KB(size_kb)
#endif
#endif
#include <stdio.h>
#include <string.h>

#include "common/db_schema.h"
#include "game_detector.h"
#include "ppsspp_emu_api.h"
#include "tracker_core.h"
#include "tracker_db.h"
#include "plugin_config.h"
#include "recovery_manager.h"
#include "journal_consolidator.h"
#include "input_combo.h"
#include "osd_notification.h"
#include "real_clock.h"
#ifdef B7_HOMOLOG_HARNESS
#include "b7_homolog.h"
#endif
#include "common/utils.h"

// PSP Module Info: Name, Attributes (0 = User Mode), Major Version, Minor Version
PSP_MODULE_INFO("GameDiaryPPSSPP", 0, 1, 0);
PSP_HEAP_SIZE_KB(1024);
PSP_NO_CREATE_MAIN_THREAD();

static SceUID g_thid = -1;
static SceUID g_evid = -1;
static volatile int g_running = 1;
static volatile int g_shutdown_status = GDIARY_OK;
static TrackerCore g_tracker;
static RealClockContext s_real_clock;

typedef enum {
    TRACKER_RUN_STATE_ACTIVE        = 0, /* Nominal tracking in progress */
    TRACKER_RUN_STATE_DORMANT       = 1, /* Game in blocklist: zero journal I/O */
    TRACKER_RUN_STATE_SAFE_DORMANT  = 2, /* Error/corruption: defensive dormancy */
    TRACKER_RUN_STATE_STORAGE_ERROR = 3  /* Double fault: dirty compensation pending */
} TrackerRuntimeState;

typedef enum {
    TRACKER_ERR_CAUSE_NONE            = 0,
    TRACKER_ERR_CAUSE_STORAGE_CORRUPT = 1,
    TRACKER_ERR_CAUSE_STORAGE_IO      = 2,
    TRACKER_ERR_CAUSE_ATTACH_FAILED   = 3
} TrackerErrorCause;

static TrackerRuntimeState s_runtime_state = TRACKER_RUN_STATE_ACTIVE;
static TrackerErrorCause s_error_cause = TRACKER_ERR_CAUSE_NONE;
static int s_dirty_compensation_needed = 0;
static int s_boot_osd_pending = 0;
static int s_load_state_osd_pending = 0;

static const char *get_error_osd_text(void) {
    switch (s_error_cause) {
        case TRACKER_ERR_CAUSE_STORAGE_CORRUPT:
            return "GameDiary - Storage Corrupt";
        case TRACKER_ERR_CAUSE_ATTACH_FAILED:
            return "GameDiary - Attach Failed";
        case TRACKER_ERR_CAUSE_STORAGE_IO:
        default:
            return "GameDiary - Storage Error";
    }
}

typedef struct {
    GameProbeFingerprint fingerprint;
    DetectedGameInfo     candidate;
    int                  candidate_hits;
} GameSwitchMonitor;

static GameSwitchMonitor s_switch_monitor;

static void tracker_log(const char *msg);

static void notify_effective_tracker_state(const char *source) {
    if (s_runtime_state == TRACKER_RUN_STATE_ACTIVE && g_tracker.is_game_active && !g_tracker.is_paused) {
        osd_notification_show("GameDiary Tracker ON", 1);
        char nmsg[128];
        snprintf(nmsg, sizeof(nmsg), "[GameDiaryPPSSPP] Auto OSD (%s): Tracker ON\n", source ? source : "event");
        tracker_log(nmsg);
    } else if (s_runtime_state == TRACKER_RUN_STATE_DORMANT) {
        osd_notification_show("GameDiary Tracker OFF", 0);
        char nmsg[128];
        snprintf(nmsg, sizeof(nmsg), "[GameDiaryPPSSPP] Auto OSD (%s): Tracker OFF\n", source ? source : "event");
        tracker_log(nmsg);
    } else if (s_runtime_state == TRACKER_RUN_STATE_SAFE_DORMANT ||
               s_runtime_state == TRACKER_RUN_STATE_STORAGE_ERROR) {
        const char *err_msg = get_error_osd_text();
        osd_notification_show(err_msg, 0);
        char nmsg[160];
        snprintf(nmsg, sizeof(nmsg),
                 "[GameDiaryPPSSPP] Auto OSD (%s): %s (state=%d)\n",
                 source ? source : "event", err_msg, (int)s_runtime_state);
        tracker_log(nmsg);
    } else {
        /* Unattached active fallback: never present false ON or ambiguous normal OFF */
        char nmsg[160];
        snprintf(nmsg, sizeof(nmsg),
                 "[GameDiaryPPSSPP] Auto OSD (%s): suppressed for state=%d (active=%d paused=%d)\n",
                 source ? source : "event", (int)s_runtime_state, g_tracker.is_game_active, g_tracker.is_paused);
        tracker_log(nmsg);
    }
}

static void evaluate_boot_tracking_state(const DetectedGameInfo *info) {
    if (!info) return;
    TrackerDbStatus init_db_status = tracker_db_query(info->game_id);
    if (init_db_status == TRACKER_DB_ERR_CORRUPT) {
        s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
        s_error_cause = TRACKER_ERR_CAUSE_STORAGE_CORRUPT;
        tracker_core_reconcile_force_pause(&g_tracker);
        s_boot_osd_pending = 1;
        tracker_log("[GameDiaryPPSSPP] tracker.dat corrupt on boot. Entering SAFE_DORMANT mode.\n");
    } else if (init_db_status == TRACKER_DB_ERR_IO) {
        s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
        s_error_cause = TRACKER_ERR_CAUSE_STORAGE_IO;
        tracker_core_reconcile_force_pause(&g_tracker);
        s_boot_osd_pending = 1;
        tracker_log("[GameDiaryPPSSPP] tracker.dat I/O error on boot. Entering SAFE_DORMANT mode.\n");
    } else if (init_db_status == TRACKER_DB_STATE_BLOCKED) {
        s_runtime_state = TRACKER_RUN_STATE_DORMANT;
        s_error_cause = TRACKER_ERR_CAUSE_NONE;
        tracker_core_reconcile_force_pause(&g_tracker);
        s_boot_osd_pending = 1;
        tracker_log("[GameDiaryPPSSPP] Game is in tracker.dat blocklist. Entering DORMANT mode.\n");
    } else {
        /* ACTIVE or NOT_FOUND (Default ON) */
        s_runtime_state = TRACKER_RUN_STATE_ACTIVE;
        int ares = tracker_core_attach_game(&g_tracker, info);
        if (ares != GDIARY_OK) {
            s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
            s_error_cause = TRACKER_ERR_CAUSE_ATTACH_FAILED;
            tracker_core_reconcile_force_pause(&g_tracker);
            s_boot_osd_pending = 1;
            char emsg[128];
            snprintf(emsg, sizeof(emsg), "[GameDiaryPPSSPP] tracker_core_attach_game failed (err=%d). Entering SAFE_DORMANT mode.\n", ares);
            tracker_log(emsg);
        } else {
            s_error_cause = TRACKER_ERR_CAUSE_NONE;
            s_boot_osd_pending = 1;
            tracker_log("[GameDiaryPPSSPP] Game attached and tracking ACTIVE.\n");
        }
    }
}

static void handle_hotkey_toggle(const DetectedGameInfo *info) {
    if (!info) return;
    s_boot_osd_pending = 0;
    s_load_state_osd_pending = 0;

    if (s_runtime_state == TRACKER_RUN_STATE_SAFE_DORMANT) {
        const char *err_msg = get_error_osd_text();
        tracker_log("[GameDiaryPPSSPP] Hotkey rejected: safe dormant active.\n");
        osd_notification_show(err_msg, 0);
    } else if (s_runtime_state == TRACKER_RUN_STATE_STORAGE_ERROR) {
        tracker_log("[GameDiaryPPSSPP] Hotkey rejected: storage error compensation pending.\n");
        osd_notification_show("GameDiary - Storage Error", 0);
    } else if (s_runtime_state == TRACKER_RUN_STATE_ACTIVE) {
        /* Active -> Toggle OFF */
        tracker_core_pause(&g_tracker);
        int add_res = tracker_db_add(info->game_id);
        if (add_res != 0) {
            /* Write failed: rollback in-memory */
            tracker_core_resume(&g_tracker);
            const char *err_msg = (add_res == TRACKER_DB_ERR_CORRUPT)
                                  ? "GameDiary - Storage Corrupt"
                                  : "GameDiary - Storage Error";
            osd_notification_show(err_msg, 0);
            tracker_log("[GameDiaryPPSSPP] Hotkey toggle OFF failed to persist. Rolled back to ACTIVE.\n");
        } else {
            s_error_cause = TRACKER_ERR_CAUSE_NONE;
            s_runtime_state = TRACKER_RUN_STATE_DORMANT;
            osd_notification_show("GameDiary Tracker OFF", 0);
            tracker_log("[GameDiaryPPSSPP] Hotkey combo: Game added to blocklist. Tracker toggled OFF\n");
        }
    } else if (s_runtime_state == TRACKER_RUN_STATE_DORMANT) {
        /* Dormant -> Toggle ON */
        int rem_res = tracker_db_remove(info->game_id);
        if (rem_res != 0) {
            const char *err_msg = (rem_res == TRACKER_DB_ERR_CORRUPT)
                                  ? "GameDiary - Storage Corrupt"
                                  : "GameDiary - Storage Error";
            osd_notification_show(err_msg, 0);
            tracker_log("[GameDiaryPPSSPP] Hotkey toggle ON failed to remove from tracker.dat.\n");
        } else {
            int att_res = tracker_core_attach_game(&g_tracker, info);
            if (att_res == GDIARY_OK) {
                s_error_cause = TRACKER_ERR_CAUSE_NONE;
                s_runtime_state = TRACKER_RUN_STATE_ACTIVE;
                osd_notification_show("GameDiary Tracker ON", 1);
                tracker_log("[GameDiaryPPSSPP] Hotkey combo: Game removed from blocklist. Tracker toggled ON\n");
            } else {
                /* Attach failed: compensate by adding back to blocklist */
                int comp_res = tracker_db_add(info->game_id);
                if (comp_res == 0) {
                    s_runtime_state = TRACKER_RUN_STATE_DORMANT;
                    osd_notification_show("GameDiary - Attach Failed", 0);
                    tracker_log("[GameDiaryPPSSPP] Attach failed; compensation restored blocklist. State remains DORMANT.\n");
                } else {
                    /* Double fault */
                    s_runtime_state = TRACKER_RUN_STATE_STORAGE_ERROR;
                    s_error_cause = TRACKER_ERR_CAUSE_STORAGE_IO;
                    s_dirty_compensation_needed = 1;
                    g_tracker.is_game_active = 0;
                    g_tracker.is_paused = 1;
                    osd_notification_show("GameDiary - Storage Error", 0);
                    tracker_log("[GameDiaryPPSSPP] CRITICAL: Double fault in toggle ON! Entering STORAGE_ERROR.\n");
                }
            }
        }
    }
}

static int reconcile_tracker_with_disk(const DetectedGameInfo *info) {
    if (!info) return 0;
    TrackerRuntimeState prev_state = s_runtime_state;

    if (s_dirty_compensation_needed) {
        tracker_log("[GameDiaryPPSSPP] Storage Error Recovery: Prioritizing dirty compensation...\n");
        int comp_res = tracker_db_add(info->game_id);
        if (comp_res == 0) {
            s_dirty_compensation_needed = 0;
            s_error_cause = TRACKER_ERR_CAUSE_NONE;
            s_runtime_state = TRACKER_RUN_STATE_DORMANT;
            tracker_log("[GameDiaryPPSSPP] Storage Error Recovery: Compensation succeeded. Restored to DORMANT.\n");
        } else {
            s_error_cause = TRACKER_ERR_CAUSE_STORAGE_IO;
            tracker_log("[GameDiaryPPSSPP] Storage Error Recovery: Retry failed. Retaining STORAGE_ERROR.\n");
        }
    } else {
        TrackerDbStatus cur_db_status = tracker_db_query(info->game_id);
        if (cur_db_status == TRACKER_DB_STATE_BLOCKED) {
            if (s_runtime_state == TRACKER_RUN_STATE_ACTIVE || (g_tracker.is_game_active && !g_tracker.is_paused)) {
                tracker_log("[GameDiaryPPSSPP] Reconciler: Disk is BLOCKED but memory is ACTIVE (Save State detected). Force pausing.\n");
                tracker_core_reconcile_force_pause(&g_tracker);
                s_error_cause = TRACKER_ERR_CAUSE_NONE;
                s_runtime_state = TRACKER_RUN_STATE_DORMANT;
            }
        } else if (cur_db_status == TRACKER_DB_STATE_ACTIVE || cur_db_status == TRACKER_DB_ERR_NOT_FOUND) {
            if (s_runtime_state == TRACKER_RUN_STATE_DORMANT ||
                (s_runtime_state == TRACKER_RUN_STATE_ACTIVE && (!g_tracker.is_game_active || g_tracker.is_paused))) {
                tracker_log("[GameDiaryPPSSPP] Reconciler: Disk is ACTIVE/NOT_FOUND but memory is paused/dormant. Attaching/resuming.\n");
                int op_res = GDIARY_OK;
                if (!g_tracker.is_game_active) {
                    op_res = tracker_core_attach_game(&g_tracker, info);
                } else if (g_tracker.is_paused) {
                    op_res = tracker_core_resume(&g_tracker);
                }
                if (op_res == GDIARY_OK && g_tracker.is_game_active && !g_tracker.is_paused) {
                    s_error_cause = TRACKER_ERR_CAUSE_NONE;
                    s_runtime_state = TRACKER_RUN_STATE_ACTIVE;
                } else {
                    tracker_core_reconcile_force_pause(&g_tracker);
                    s_error_cause = TRACKER_ERR_CAUSE_ATTACH_FAILED;
                    s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
                    tracker_log("[GameDiaryPPSSPP] Reconciler: Failed to attach/resume; entering SAFE_DORMANT.\n");
                }
            }
        } else if (cur_db_status == TRACKER_DB_ERR_CORRUPT || cur_db_status == TRACKER_DB_ERR_IO) {
            if (s_runtime_state != TRACKER_RUN_STATE_SAFE_DORMANT) {
                tracker_log("[GameDiaryPPSSPP] Reconciler: Disk error/corrupt detected. Transitioning to SAFE_DORMANT.\n");
                tracker_core_reconcile_force_pause(&g_tracker);
                s_error_cause = (cur_db_status == TRACKER_DB_ERR_CORRUPT)
                                ? TRACKER_ERR_CAUSE_STORAGE_CORRUPT
                                : TRACKER_ERR_CAUSE_STORAGE_IO;
                s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
            }
        }
    }

    return (s_runtime_state != prev_state) ? 1 : 0;
}

static void process_hook_and_auto_osd(const DetectedGameInfo *info, int hook_res, u32 now_ms, u32 *last_tick_time_ms) {
    if (hook_res == OSD_HOOK_RECOVERED) {
        /* Load State detected via hook recovery: cancel any restored hotkey hold and reconcile immediately */
        input_combo_cancel_hold();
        osd_notification_on_time_discontinuity(now_ms);
        s_boot_osd_pending = 0;
        s_load_state_osd_pending = 1;
        reconcile_tracker_with_disk(info);
        s_load_state_osd_pending = 0;
        notify_effective_tracker_state("load_state");
        if (last_tick_time_ms) {
            *last_tick_time_ms = now_ms;
        }
        return;
    }

    if (s_load_state_osd_pending && hook_res != OSD_HOOK_FAILED) {
        reconcile_tracker_with_disk(info);
        s_load_state_osd_pending = 0;
        notify_effective_tracker_state("load_state");
        if (last_tick_time_ms) {
            *last_tick_time_ms = now_ms;
        }
    }

    if (s_boot_osd_pending && hook_res != OSD_HOOK_FAILED) {
        s_boot_osd_pending = 0;
        notify_effective_tracker_state("boot");
    }
}

static int poll_and_handle_game_switch(DetectedGameInfo *cur_info,
                                       GameSwitchMonitor *mon,
                                       int hook_res,
                                       u32 now_ms,
                                       u32 *last_tick_time_ms) {
    if (!cur_info || !mon) return 0;

    DetectedGameInfo probed_info;
    int probe_res = game_detector_poll_runtime_change(cur_info, &mon->fingerprint, &probed_info);

    if (probe_res <= 0 || !probed_info.is_identified ||
        strcmp(probed_info.game_id, cur_info->game_id) == 0) {
        /* Unchanged or transient error: reset candidate hysteresis, never disturb active session */
        mon->candidate_hits = 0;
        return 0;
    }

    /* New candidate game detected: require 2 consecutive valid probes to confirm */
    if (mon->candidate_hits == 0 || strcmp(mon->candidate.game_id, probed_info.game_id) != 0) {
        mon->candidate = probed_info;
        mon->candidate_hits = 1;
        return 0;
    }

    /* 2nd consecutive match: confirmed runtime game switch! */
    mon->candidate_hits = 0;

    char smsg[256];
    snprintf(smsg, sizeof(smsg), "[GameDiaryPPSSPP] Runtime game switch confirmed: %s -> %s ('%s')\n",
             cur_info->game_id, probed_info.game_id, probed_info.game_title);
    tracker_log(smsg);

    if (g_tracker.is_game_active) {
        int close_res = tracker_core_close_active_game(&g_tracker);
        if (close_res != GDIARY_OK) {
            tracker_log("[GameDiaryPPSSPP] Error closing previous game during switch. Entering SAFE_DORMANT.\n");
            tracker_core_reconcile_force_pause(&g_tracker);
            s_error_cause = TRACKER_ERR_CAUSE_STORAGE_IO;
            s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
            if (hook_res != OSD_HOOK_FAILED) {
                notify_effective_tracker_state("game_switch");
            }
            return -1;
        }
    }

    *cur_info = probed_info;
    memset(&mon->fingerprint, 0, sizeof(mon->fingerprint));
    s_boot_osd_pending = 0;
    s_load_state_osd_pending = 0;
    memset(&s_switch_monitor, 0, sizeof(s_switch_monitor));
    s_dirty_compensation_needed = 0;

    /* Self-exclusion check on new game */
    if (strcmp(cur_info->game_id, GDIARY_SELF_ID) == 0 ||
        (cur_info->is_homebrew && strstr(cur_info->found_pbp_path, "GAMEDIARY") != NULL)) {
        tracker_core_reconcile_force_pause(&g_tracker);
        s_error_cause = TRACKER_ERR_CAUSE_NONE;
        s_runtime_state = TRACKER_RUN_STATE_DORMANT;
        return 1;
    }

    if (!plugin_config_should_capture(cur_info)) {
        tracker_core_reconcile_force_pause(&g_tracker);
        s_error_cause = TRACKER_ERR_CAUSE_NONE;
        s_runtime_state = TRACKER_RUN_STATE_DORMANT;
        if (hook_res != OSD_HOOK_FAILED) {
            notify_effective_tracker_state("game_switch");
        }
        return 1;
    }

    TrackerDbStatus db_status = tracker_db_query(cur_info->game_id);
    if (db_status == TRACKER_DB_ERR_CORRUPT || db_status == TRACKER_DB_ERR_IO) {
        tracker_core_reconcile_force_pause(&g_tracker);
        s_error_cause = (db_status == TRACKER_DB_ERR_CORRUPT)
                        ? TRACKER_ERR_CAUSE_STORAGE_CORRUPT
                        : TRACKER_ERR_CAUSE_STORAGE_IO;
        s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
        tracker_log("[GameDiaryPPSSPP] Game switch: tracker.dat corrupt/IO error. Entering SAFE_DORMANT.\n");
        if (hook_res != OSD_HOOK_FAILED) {
            notify_effective_tracker_state("game_switch");
        }
    } else if (db_status == TRACKER_DB_STATE_BLOCKED) {
        tracker_core_reconcile_force_pause(&g_tracker);
        s_error_cause = TRACKER_ERR_CAUSE_NONE;
        s_runtime_state = TRACKER_RUN_STATE_DORMANT;
        if (hook_res != OSD_HOOK_FAILED) {
            notify_effective_tracker_state("game_switch");
        }
    } else {
        int ares = tracker_core_attach_game(&g_tracker, cur_info);
        if (ares != GDIARY_OK) {
            tracker_core_reconcile_force_pause(&g_tracker);
            s_error_cause = TRACKER_ERR_CAUSE_ATTACH_FAILED;
            s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
            tracker_log("[GameDiaryPPSSPP] Game switch: attach_game failed. Entering SAFE_DORMANT.\n");
            if (hook_res != OSD_HOOK_FAILED) {
                notify_effective_tracker_state("game_switch");
            }
        } else {
            s_error_cause = TRACKER_ERR_CAUSE_NONE;
            s_runtime_state = TRACKER_RUN_STATE_ACTIVE;
            if (hook_res != OSD_HOOK_FAILED) {
                notify_effective_tracker_state("game_switch");
            }
            if (last_tick_time_ms) {
                *last_tick_time_ms = now_ms;
            }
        }
    }

    return 1;
}

static void tracker_log(const char *msg) {
    sceIoMkdir("ms0:/PSP", 0777);
    sceIoMkdir("ms0:/PSP/COMMON", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary", 0777);
    SceUID fd = sceIoOpen("ms0:/PSP/COMMON/GameDiary/tracker.log", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, msg, strlen(msg));
        sceIoClose(fd);
    }
}

static SceUInt compute_adaptive_wait_us(double speed_ratio, int ui_urgent) {
    /*
     * tracker_wait_tick_or_stop() sleeps in virtual emulated microseconds.
     * Target ~25ms real-time when UI is urgent (hotkey held / OSD active) and
     * ~50ms real-time when idle, clamped to [1000us, 10000us] emulated so
     * nominal/turbo (1.0x+) keeps 10ms slices and slow emulation (<1.0x)
     * maintains ~25-50ms real polling without busy-looping.
     */
    double s = speed_ratio;
    if (s < 0.05) s = 0.05;
    if (s > 1.0)  s = 1.0;
    double target_real_us = ui_urgent ? 25000.0 : 50000.0;
    SceUInt wait_us = (SceUInt)(target_real_us * s);
    if (wait_us < 1000U)  wait_us = 1000U;
    if (wait_us > 10000U) wait_us = 10000U;
    return wait_us;
}

static int tracker_wait_tick_or_stop(SceUInt micro_seconds) {
    if (!g_running) {
        return 1;
    }

    if (g_evid >= 0) {
        SceUInt timeout = micro_seconds;
        u32 out_bits = 0;
        int res = sceKernelWaitEventFlagCB(g_evid, 1, PSP_EVENT_WAITOR | PSP_EVENT_WAITCLEAR, &out_bits, &timeout);
        if (res == 0 || (out_bits & 1)) {
            return 1; // Stop signaled
        }
        if (res == (int)SCE_KERNEL_ERROR_WAIT_TIMEOUT) {
            // Normal interval elapsed without stop signal
            return !g_running;
        }
        // Abnormal Event Flag error (e.g. EVF deleted, CAN_NOT_WAIT, invalid handle)
        // Apply fallback delay to avoid tight spinning and check g_running
        sceKernelDelayThread((micro_seconds > 100000) ? 100000 : micro_seconds);
        return !g_running;
    } else {
        // Fallback: poll in 100ms slices if event flag unavailable
        SceUInt elapsed = 0;
        while (g_running && elapsed < micro_seconds) {
            SceUInt slice = (micro_seconds - elapsed > 100000) ? 100000 : (micro_seconds - elapsed);
            sceKernelDelayThread(slice);
            elapsed += slice;
        }
        return !g_running;
    }
}

static int tracker_thread_entry(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    tracker_log("[GameDiaryPPSSPP] Thread entered.\n");

    // Initialize per-game tracker database path and state
    tracker_db_set_path(TRACKER_DB_DEFAULT_PATH);
    s_runtime_state = TRACKER_RUN_STATE_ACTIVE;
    s_dirty_compensation_needed = 0;
    s_boot_osd_pending = 0;
    s_load_state_osd_pending = 0;
    memset(&s_switch_monitor, 0, sizeof(s_switch_monitor));

    // Load plugin configuration (reads ms0:/PSP/COMMON/GameDiary/plugin.dat)
    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    char cfg_msg[192];
    snprintf(cfg_msg, sizeof(cfg_msg),
             "[GameDiaryPPSSPP] Loaded plugin.dat: icon_enabled=%d psp=%d ps1=%d hb=%d app=%d unk=%d hotkey=%d tracker_enabled=%d\n",
             cfg->icon_enabled, cfg->capture_psp, cfg->capture_ps1, cfg->capture_homebrew,
             cfg->capture_psp_app, cfg->capture_unknown, cfg->hotkey_enabled, cfg->tracker_enabled);
    tracker_log(cfg_msg);

    // Poll for game detection (up to 3 seconds) BEFORE boot recovery
    DetectedGameInfo info;
    int detected = 0;
    int ambiguous_reported = 0;
    for (int i = 0; i < 30 && g_running; i++) {
        memset(&info, 0, sizeof(info));
        int res = game_detector_identify_from_file(NULL, &info);
        if (info.is_ambiguous) {
            if (!ambiguous_reported) {
                tracker_log("[GameDiaryPPSSPP] Ambiguous homebrew candidates detected. Identification aborted to prevent database pollution.\n");
                ppsspp_send_debug_output("[GameDiaryPPSSPP] Ambiguous homebrew candidates detected. Identification aborted.\n", 83);
                ambiguous_reported = 1;
            }
            break;
        }
        if (res == GDIARY_OK && info.is_identified) {
            detected = 1;
            char msg[512];
            snprintf(msg, sizeof(msg), "[GameDiaryPPSSPP] Detected game: id=%s title='%s' path=%s hb=%d uid=0x%08X\n",
                     info.game_id, info.game_title, info.found_pbp_path, info.is_homebrew, (unsigned int)info.game_uid);
            tracker_log(msg);
            break;
        }
        sceKernelDelayThread(100000); // 100ms
    }

    // Check self-exclusion: Don't track GameDiary itself and NEVER run boot recovery inside GameDiary
    int is_self = 0;
    char active_mod[32];
    memset(active_mod, 0, sizeof(active_mod));
    if (game_detector_get_active_module(active_mod, sizeof(active_mod), NULL, NULL) == GDIARY_OK) {
        if (strcmp(active_mod, "GameDiaryApp") == 0 || strcmp(active_mod, "GameDiary") == 0) {
            is_self = 1;
        }
    }
    if (!is_self && detected) {
        if (strcmp(info.game_id, GDIARY_SELF_ID) == 0 ||
            (info.is_homebrew && strstr(info.found_pbp_path, "GAMEDIARY") != NULL)) {
            is_self = 1;
        }
    }

    if (is_self) {
        tracker_log("[GameDiaryPPSSPP] Self-exclusion triggered. Skipping tracker and boot recovery.\n");
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Self-detected GameDiary, skipping tracker and recovery.\n", 69);
        while (g_running) {
            if (tracker_wait_tick_or_stop(1000000)) {
                break;
            }
        }
        return 0;
    }

    if (!detected) {
        tracker_log("[GameDiaryPPSSPP] No game or homebrew detected. Tracker idle.\n");
        ppsspp_send_debug_output("[GameDiaryPPSSPP] No game or homebrew detected. Tracker idle.\n", 61);
        while (g_running) {
            if (tracker_wait_tick_or_stop(1000000)) {
                break;
            }
        }
        return 0;
    }

    // Boot recovery runs ONLY for actual games/homebrews being tracked, never for GameDiary itself
    tracker_log("[GameDiaryPPSSPP] Running boot recovery...\n");
    RecoveryResult boot_rec;
    int rec_ret = recovery_manager_check_and_recover("ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals", &boot_rec);
    char boot_msg[256];
    snprintf(boot_msg, sizeof(boot_msg), "[GameDiaryPPSSPP] Boot recovery finished: ret=%d status=%d gen=%u games=%u sessions=%u details='%s'\n",
             rec_ret, boot_rec.status, (unsigned int)boot_rec.generation_id, (unsigned int)boot_rec.games_count, (unsigned int)boot_rec.sessions_count, boot_rec.details);
    tracker_log(boot_msg);

    if (rec_ret != GDIARY_OK || boot_rec.status == RECOVERY_FAILED) {
        s_runtime_state = TRACKER_RUN_STATE_SAFE_DORMANT;
        s_error_cause = TRACKER_ERR_CAUSE_STORAGE_IO;
        tracker_log("[GameDiaryPPSSPP] Boot recovery failed. Entering SAFE_DORMANT; skipping tracker_core and journal I/O.\n");
        while (g_running) {
            if (tracker_wait_tick_or_stop(1000000)) {
                break;
            }
        }
        return 0;
    }

    // Category filter: check if tracking this category is enabled in plugin.dat
    if (!plugin_config_should_capture(&info)) {
        char cmsg[192];
        snprintf(cmsg, sizeof(cmsg),
                 "[GameDiaryPPSSPP] Tracking disabled by plugin.dat for game %s (cat='%s', hb=%d). Tracker idle.\n",
                 info.game_id, info.category, info.is_homebrew);
        tracker_log(cmsg);
        ppsspp_send_debug_output(cmsg, strlen(cmsg));
        while (g_running) {
            if (tracker_wait_tick_or_stop(1000000)) {
                break;
            }
        }
        return 0;
    }

    // Initialize production tracker core (boot recovery already executed once above)
    tracker_log("[GameDiaryPPSSPP] Initializing tracker_core...\n");
    clock_provider_init("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp");
    tracker_core_init_ex(&g_tracker, "ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals", 1);
    tracker_log("[GameDiaryPPSSPP] tracker_core initialized successfully.\n");

    input_combo_reset();
    osd_notification_init();
    int boot_hook_res = osd_notification_install_hook();

    // Check and execute legacy migration if plugin.dat has legacy tracker_disabled == 1
    if (plugin_config_has_legacy_tracker_disabled()) {
        tracker_log("[GameDiaryPPSSPP] Migrating legacy tracker_disabled=1 from plugin.dat to tracker.dat...\n");
        int mig_res = tracker_db_add(info.game_id);
        if (mig_res == 0) {
            plugin_config_clear_legacy_tracker_disabled();
            tracker_log("[GameDiaryPPSSPP] Migration succeeded: byte 11 cleared, game added to tracker.dat\n");
        } else {
            char emsg[128];
            snprintf(emsg, sizeof(emsg), "[GameDiaryPPSSPP] Migration failed to write tracker.dat (err=%d)\n", mig_res);
            tracker_log(emsg);
        }
    }

    // Determine initial tracking state based on tracker.dat query
    evaluate_boot_tracking_state(&info);

    int tick_count = 0;
#ifdef B7_HOMOLOG_HARNESS
    b7_homolog_init();
#endif
    real_clock_init(&s_real_clock);
    u32 last_tick_time_ms = real_clock_update(&s_real_clock, 0, NULL);
    {
        char imsg[256];
        snprintf(imsg, sizeof(imsg),
                 "[HK_DIAG_A_INIT] subsec=%d wall_valid=%d anchor_host=%llu anchor_real=%llu now_real=%llu spd_milli=%u\n",
                 s_real_clock.subsecond_capable, s_real_clock.wall_valid,
                 (unsigned long long)s_real_clock.anchor_host_us,
                 (unsigned long long)s_real_clock.anchor_real_us,
                 (unsigned long long)s_real_clock.now_real_us,
                 (unsigned int)(s_real_clock.speed_ratio * 1000.0));
        tracker_log(imsg);
    }
    osd_notification_set_real_time_ms(last_tick_time_ms);
    VirtualEmuTime init_emu;
    clock_provider_get_emu_time(&init_emu);
    u64 last_probe_emu_us = init_emu.emu_time_us;
    u64 last_flip_emu_us  = init_emu.emu_time_us;
    u64 last_seen_host_epoch = g_tracker.filter.last_host_epoch;

    /* Show initial boot OSD immediately if presentation hook is already available */
    if (s_boot_osd_pending && boot_hook_res != OSD_HOOK_FAILED) {
        s_boot_osd_pending = 0;
        notify_effective_tracker_state("boot");
    }

    // Main tracking loop with adaptive real-time slices (10ms nominal, scaled down under slow emulation)
    while (g_running) {
        const PluginConfigRuntime *wait_cfg = plugin_config_get();
        int wait_urgent = input_combo_is_holding() ||
                          input_combo_is_combo_pressed(wait_cfg->hotkey_enabled) ||
                          osd_notification_is_banner_pending();
        SceUInt wait_us = compute_adaptive_wait_us(s_real_clock.speed_ratio, wait_urgent);
        if (tracker_wait_tick_or_stop(wait_us)) {
            break; // Stop signaled immediately, exit loop without extra tick
        }
        if (!g_running) {
            break;
        }

        const PluginConfigRuntime *cur_cfg = plugin_config_get();
        int ui_urgent = input_combo_is_holding() ||
                        input_combo_is_combo_pressed(cur_cfg->hotkey_enabled) ||
                        osd_notification_is_banner_pending();
        int emu_regressed = 0;
        u32 now_ms = real_clock_update(&s_real_clock, ui_urgent, &emu_regressed);
        {
            InputComboDiagClockSnap csnap;
            csnap.now_real_us = s_real_clock.now_real_us;
            csnap.before_real_us = s_real_clock.diag_last_before_real_us;
            csnap.after_real_us = s_real_clock.diag_last_after_real_us;
            csnap.host_us = s_real_clock.last_seen_host_us;
            csnap.emu_us = s_real_clock.diag_last_raw_emu_us;
            csnap.anchor_host_us = s_real_clock.anchor_host_us;
            csnap.anchor_real_us = s_real_clock.anchor_real_us;
            csnap.ceiling_us = s_real_clock.diag_last_ceiling_us;
            csnap.speed_milli = (u32)(s_real_clock.speed_ratio * 1000.0);
            csnap.probe_count = s_real_clock.probe_count;
            csnap.subsecond_capable = s_real_clock.subsecond_capable;
            input_combo_diag_record_clock(&csnap);
        }
        osd_notification_set_real_time_ms(now_ms);
        if (emu_regressed) {
            input_combo_cancel_hold();
            input_combo_diag_note_cancel(INPUT_COMBO_OUTCOME_EMU_REGRESS, now_ms);
            osd_notification_on_time_discontinuity(now_ms);
        }
#ifdef B7_HOMOLOG_HARNESS
        if (b7_homolog_is_enabled()) {
            int rstate = (int)s_runtime_state;
            b7_homolog_tick(now_ms, &s_real_clock, &g_tracker, &info, &rstate, tracker_log);
            s_runtime_state = (TrackerRuntimeState)rstate;
        }
#endif

        // Ensure presentation hook is installed once game module is resident and handle boot/Load State auto-OSD
        int hook_res = osd_notification_install_hook();
        process_hook_and_auto_osd(&info, hook_res, now_ms, &last_tick_time_ms);

        // 1. Hotkey detection (L + R + SELECT held for 2.0s)
        InputComboEvent ev = input_combo_poll(now_ms, cur_cfg->hotkey_enabled);
        {
            InputComboDiagSummary dsum;
            while (input_combo_diag_pop_summary(&dsum)) {
                char dmsg[512];
                snprintf(dmsg, sizeof(dmsg),
                         "[HK_DIAG_A #%u] out=%d fired=%d start=%u fired_ms=%u end=%u accum=%u rem=%u "
                         "polls=%u gap_max=%u res=%d btn_down=0x%08X btn_end=0x%08X "
                         "s_spd=%u e_spd=%u s_real=%llu e_real=%llu s_host=%llu e_host=%llu "
                         "s_emu=%llu e_emu=%llu s_ceil=%llu e_ceil=%llu s_anch=(%llu,%llu) e_anch=(%llu,%llu) probes=%u->%u\n",
                         (unsigned int)dsum.attempt_id, (int)dsum.outcome, dsum.was_fired,
                         (unsigned int)dsum.start_now_ms, (unsigned int)dsum.fired_now_ms,
                         (unsigned int)dsum.end_now_ms, (unsigned int)dsum.accum_ms, (unsigned int)dsum.remaining_ms,
                         (unsigned int)dsum.poll_count, (unsigned int)dsum.max_gap_ms,
                         dsum.last_peek_res, (unsigned int)dsum.down_buttons, (unsigned int)dsum.up_buttons,
                         (unsigned int)dsum.start_clk.speed_milli, (unsigned int)dsum.end_clk.speed_milli,
                         (unsigned long long)dsum.start_clk.now_real_us, (unsigned long long)dsum.end_clk.now_real_us,
                         (unsigned long long)dsum.start_clk.host_us, (unsigned long long)dsum.end_clk.host_us,
                         (unsigned long long)dsum.start_clk.emu_us, (unsigned long long)dsum.end_clk.emu_us,
                         (unsigned long long)dsum.start_clk.ceiling_us, (unsigned long long)dsum.end_clk.ceiling_us,
                         (unsigned long long)dsum.start_clk.anchor_host_us, (unsigned long long)dsum.start_clk.anchor_real_us,
                         (unsigned long long)dsum.end_clk.anchor_host_us, (unsigned long long)dsum.end_clk.anchor_real_us,
                         (unsigned int)dsum.start_clk.probe_count, (unsigned int)dsum.end_clk.probe_count);
                tracker_log(dmsg);
            }
        }
        int trigger_toggle = (ev == INPUT_COMBO_TOGGLE);

        // Check external test trigger file if present
        SceUID tfd = sceIoOpen("ms0:/PSP/COMMON/GameDiary/test_trigger.cmd", PSP_O_RDONLY, 0777);
        if (tfd >= 0) {
            sceIoClose(tfd);
            sceIoRemove("ms0:/PSP/COMMON/GameDiary/test_trigger.cmd");
            trigger_toggle = 1;
        }

        if (trigger_toggle) {
            handle_hotkey_toggle(&info);
        }

        // 2. Render OSD notification if active (fallback path if presentation hook not installed or stale)
        if (osd_notification_should_use_fallback(now_ms) && osd_notification_is_active(now_ms)) {
#ifndef TESTING
            sceDisplayWaitVblankStart();
#endif
            osd_notification_render(now_ms);
        }

        // 3. Adaptive Model C probing (10ms..1000ms virtual depending on speed ratio)
        VirtualEmuTime cur_emu_probe;
        clock_provider_get_emu_time(&cur_emu_probe);
        u64 emu_since_probe = (cur_emu_probe.emu_time_us >= last_probe_emu_us)
                              ? (cur_emu_probe.emu_time_us - last_probe_emu_us)
                              : 1000000ULL;
        u64 emu_since_flip  = (cur_emu_probe.emu_time_us >= last_flip_emu_us)
                              ? (cur_emu_probe.emu_time_us - last_flip_emu_us)
                              : 0ULL;
        u32 wall_since_probe_ms = now_ms - last_tick_time_ms;

        if (clock_filter_should_probe(&g_tracker.filter, emu_since_probe, emu_since_flip, wall_since_probe_ms)) {
            last_probe_emu_us = cur_emu_probe.emu_time_us;
            last_tick_time_ms = now_ms;

            /* ========================================================
             * Etapa 0: Detecção de troca de jogo em runtime (B2)
             * ======================================================== */
            poll_and_handle_game_switch(&info, &s_switch_monitor, hook_res, now_ms, &last_tick_time_ms);

            /* ========================================================
             * Etapa A: Reconciliação com disco e prioridade de compensação
             * ======================================================== */
            int state_changed = reconcile_tracker_with_disk(&info);
            if (state_changed) {
                if (hook_res != OSD_HOOK_FAILED) {
                    notify_effective_tracker_state("reconcile");
                } else {
                    s_load_state_osd_pending = 1;
                }
            }

            /* ========================================================
             * Etapa B: Tick de contabilização (Modelo C)
             * ======================================================== */
            if (s_runtime_state == TRACKER_RUN_STATE_ACTIVE && g_tracker.is_game_active && !g_tracker.is_paused) {
                u32 prev_credited = g_tracker.filter.session_accumulated_credited_s;
                tracker_core_tick(&g_tracker);
                if (g_tracker.filter.last_host_epoch != last_seen_host_epoch) {
                    last_seen_host_epoch = g_tracker.filter.last_host_epoch;
                    last_flip_emu_us = cur_emu_probe.emu_time_us;
                }
                if (g_tracker.filter.session_accumulated_credited_s != prev_credited) {
                    tick_count++;
                    if (tick_count % 5 == 0) {
                        char tmsg[128];
                        u32 total_mem_s = g_tracker.session_accumulated_credited_s + g_tracker.slice_accumulated_credited_s;
                        snprintf(tmsg, sizeof(tmsg), "[GameDiaryPPSSPP] Tick #%d, session_accum=%us (canonical=%us, slice_pending=%us)\n",
                                 tick_count, (unsigned int)total_mem_s, (unsigned int)g_tracker.session_total_seconds,
                                 (unsigned int)g_tracker.slice_accumulated_credited_s);
                        tracker_log(tmsg);
                    }
                }
            }
        }
    }

    // Flush and consolidate on exit
    tracker_log("[GameDiaryPPSSPP] Shutting down tracker_core...\n");
    int shut_res = tracker_core_shutdown(&g_tracker);
    if (shut_res != GDIARY_OK) {
        char smsg[128];
        snprintf(smsg, sizeof(smsg), "[GameDiaryPPSSPP] Warning: tracker_core_shutdown returned error: %d\n", shut_res);
        tracker_log(smsg);
    }
    g_shutdown_status = shut_res;
    osd_notification_shutdown();
    tracker_log("[GameDiaryPPSSPP] Shutdown complete.\n");
    return 0; // Worker thread entry point MUST always return 0 on normal exit
}

int module_start(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    ppsspp_send_debug_output("[GameDiaryPPSSPP] module_start() called\n", 40);

    g_running = 1;

    // Create Event Flag for immediate wake-up BEFORE creating worker thread
    g_evid = sceKernelCreateEventFlag("GameDiaryStopEvf", 0, 0, NULL);
    if (g_evid < 0) {
        tracker_log("[GameDiaryPPSSPP] Error: Failed to create stop event flag\n");
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Failed to create stop event flag\n", 51);
        return g_evid;
    }

    // Create background worker thread with user priority (0x18) and 64KB stack
    g_thid = sceKernelCreateThread("GameDiaryTrackThread", tracker_thread_entry, 0x18, 0x10000, 0, NULL);
    if (g_thid >= 0) {
        int start_res = sceKernelStartThread(g_thid, 0, NULL);
        if (start_res < 0) {
            tracker_log("[GameDiaryPPSSPP] Failed to start thread\n");
            sceKernelDeleteThread(g_thid);
            g_thid = -1;
            if (g_evid >= 0) {
                int evf_res = sceKernelDeleteEventFlag(g_evid);
                if (evf_res >= 0 || evf_res == (int)SCE_KERNEL_ERROR_UNKNOWN_EVFID) {
                    g_evid = -1;
                }
            }
            return start_res;
        }
    } else {
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Failed to create thread\n", 42);
        if (g_evid >= 0) {
            int evf_res = sceKernelDeleteEventFlag(g_evid);
            if (evf_res >= 0 || evf_res == (int)SCE_KERNEL_ERROR_UNKNOWN_EVFID) {
                g_evid = -1;
            }
        }
        return g_thid;
    }

    return 0;
}

int module_stop(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    ppsspp_send_debug_output("[GameDiaryPPSSPP] module_stop() called\n", 39);

    // 1. Signal that shutdown is requested
    g_running = 0;

    // Idempotent guard: if thread is not active, clean up any event flag and return 0
    if (g_thid < 0) {
        if (g_evid >= 0) {
            int evf_res = sceKernelDeleteEventFlag(g_evid);
            if (evf_res >= 0 || evf_res == (int)SCE_KERNEL_ERROR_UNKNOWN_EVFID) {
                g_evid = -1;
            } else {
                char err_msg[128];
                snprintf(err_msg, sizeof(err_msg), "[GameDiaryPPSSPP] Warning: sceKernelDeleteEventFlag failed: 0x%08X\n", (unsigned int)evf_res);
                tracker_log(err_msg);
                return evf_res;
            }
        }
        return 0;
    }

    // 2. Wake up worker immediately via Event Flag
    if (g_evid >= 0) {
        int set_res = sceKernelSetEventFlag(g_evid, 1);
        if (set_res < 0) {
            char err_msg[128];
            snprintf(err_msg, sizeof(err_msg), "[GameDiaryPPSSPP] Warning: Failed to set stop event flag: 0x%08X\n", (unsigned int)set_res);
            tracker_log(err_msg);
            // Non-fatal: worker fallback 1.0s timeout in tracker_wait_tick_or_stop will still wake it up
        }
    }

    // 3. Wait cooperatively for the worker thread to exit completely.
    // Rule: Never use terminate/delete; never return while thread is still running.
    int thread_confirmed_dead = 0;

    while (!thread_confirmed_dead) {
        SceUInt wait_chunk = 250000; // 250ms chunks
        int wait_res = sceKernelWaitThreadEnd(g_thid, &wait_chunk);
        (void)wait_res;

        // Inspect real thread status via sceKernelReferThreadStatus
        SceKernelThreadInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        int ref_res = sceKernelReferThreadStatus(g_thid, &info);

        if (ref_res >= 0) {
            // Real thread info successfully retrieved: verify actual status
            if (info.status & PSP_THREAD_KILLED) {
                // Thread manager killed the thread (e.g. stack overflow/crash).
                // This is an unexpected lifecycle failure: cooperative shutdown was NOT cleanly executed!
                //
                // CRITICAL ASYNC I/O LIFETIME RULE (PPSSPP v1.20.4, commit fa50bb1):
                // In PPSSPP v1.20.4, sceIoWrite() passes a raw pointer to the worker's stack to
                // AsyncIOManager (ev.buf = data_ptr) which executes on native thread ioManagerThread.
                // If the worker thread was killed during or immediately following an async write,
                // calling sceKernelDeleteThread(g_thid) invokes PSPThread::Cleanup() -> FreeStack(),
                // immediately freeing the 64KB stack block in userMemory. If ioManagerThread is still
                // executing or about to execute WriteFile(), this causes a severe Use-After-Free / race condition.
                //
                // Therefore, we MUST NOT delete the thread kernel object when PSP_THREAD_KILLED is detected.
                // Retaining g_thid keeps the stack memory pinned and valid during individual module unload
                // (sceKernelUnloadModule), where module code memory is freed but thread objects remain intact.
                //
                // HOST ARCHITECTURE LIMITATION & THREE-SCENARIO TEARDOWN ORDER (PPSSPP v1.20.4, commit fa50bb1):
                // 1. Scenario A (Individual Module Unload / sceKernelUnloadModule):
                //    module->Cleanup() calls FreeCodeMemory() (.text/.data/.bss).
                //    Because g_thid was NOT deleted, the thread object remains in kernelObjects and its 64KB
                //    stack remains intact in userMemory. When ioManagerThread executes, it accesses valid stack memory.
                // 2. Scenario B (Executable Reload / sceKernelLoadExec) & Scenario C (Global Shutdown / CPU_Shutdown):
                //    PPSSPP executes __KernelShutdown() (Core/HLE/sceKernel.cpp:181-226).
                //    At line 190, kernelObjects.Clear() unconditionally deletes ALL thread objects, calling
                //    PSPThread::Cleanup() -> FreeStack(), releasing all stacks in userMemory.
                //    At line 219, __IoShutdown() calls ioManager.SyncThread() and joins ioManagerThread.
                //    Because line 190 precedes line 219, retaining g_thid CANNOT prevent FreeStack() during global
                //    shutdown or LoadExec. If an asynchronous I/O operation was in flight on the worker stack
                //    when the thread died, a host race condition exists if global shutdown or LoadExec is triggered
                //    before the native I/O thread finishes writing. Guest code cannot intercept or reorder host shutdown.
                // 3. sceIoLseek only invokes ioManager.SyncThread() if ioManager.HasOperation(f->handle)
                //    is true for that specific file handle. If the worker was killed during consolidation,
                //    session flush, or recovery, the pending I/O may reside on another descriptor
                //    (e.g. sessions.tmp, games.tmp, manifest.dat) while g_tracker.engine.fd is closed (-1)
                //    or idle. Guest code has no supported mechanism to enumerate or drain anonymous fds.
                // 4. sceIoClose() returns SCE_KERNEL_ERROR_ASYNC_BUSY (0x80020329) if an operation is
                //    pending on the handle, rather than waiting for completion.
                // 5. sceIoSync() is a complete no-op in PPSSPP v1.20.4.
                //
                // Therefore, attempting to seek/close g_tracker.engine.fd is a best-effort cleanup of the
                // primary engine descriptor only, NOT a guarantee of global AsyncIO draining.
                if (g_tracker.engine.fd >= 0) {
                    sceIoLseek(g_tracker.engine.fd, 0, PSP_SEEK_CUR);
                    int close_res = sceIoClose(g_tracker.engine.fd);
                    if (close_res < 0) {
                        char cmsg[128];
                        snprintf(cmsg, sizeof(cmsg), "[GameDiaryPPSSPP] Note: sceIoClose returned 0x%08X (busy/pending)\n", (unsigned int)close_res);
                        tracker_log(cmsg);
                    }
                    g_tracker.engine.fd = -1;
                    g_tracker.engine.is_open = 0;
                }
                char err_msg[256];
                snprintf(err_msg, sizeof(err_msg),
                         "[GameDiaryPPSSPP] Error: Worker thread was KILLED unexpectedly (status=0x%02X). "
                         "Preserving stack memory to prevent AsyncIO Use-After-Free. Returning CAN_NOT_STOP.\n",
                         (unsigned int)info.status);
                tracker_log(err_msg);
                ppsspp_send_debug_output(err_msg, strlen(err_msg));

                // Retain g_thid intentionally: do NOT call sceKernelDeleteThread(g_thid)
                // Delete Event Flag as it holds no I/O buffer
                if (g_evid >= 0) {
                    sceKernelDeleteEventFlag(g_evid);
                    g_evid = -1;
                }
                return (int)SCE_KERNEL_ERROR_CAN_NOT_STOP;
            }
            if (info.status & PSP_THREAD_STOPPED) {
                thread_confirmed_dead = 1;
                break;
            }
            // Thread is still RUNNING, READY, WAITING or SUSPENDED.
            // module_stop MUST NOT return while thread is running!
            // Delay briefly and continue waiting.
            sceKernelDelayThread(10000); // 10ms
        } else {
            // sceKernelReferThreadStatus failed.
            // Rule 8: Do NOT assume SCE_KERNEL_ERROR_UNKNOWN_THID means thread finished.
            // Check exit status as a secondary check if thread is dormant.
            int exit_status = sceKernelGetThreadExitStatus(g_thid);
            if (exit_status != (int)SCE_KERNEL_ERROR_NOT_DORMANT &&
                exit_status != (int)SCE_KERNEL_ERROR_UNKNOWN_THID &&
                exit_status >= 0) {
                thread_confirmed_dead = 1;
                break;
            }
            // Delay briefly before retrying
            sceKernelDelayThread(10000); // 10ms
        }
    }

    // 4. Thread confirmed DORMANT: safely delete thread kernel object to release stack
    int del_res = sceKernelDeleteThread(g_thid);
    if (del_res < 0) {
        char err_msg[128];
        snprintf(err_msg, sizeof(err_msg), "[GameDiaryPPSSPP] Error: sceKernelDeleteThread failed: 0x%08X\n", (unsigned int)del_res);
        tracker_log(err_msg);
        return del_res;
    }
    g_thid = -1;

    // 5. Delete Event Flag after thread has terminated and been deleted
    if (g_evid >= 0) {
        int evf_res = sceKernelDeleteEventFlag(g_evid);
        if (evf_res < 0 && evf_res != (int)SCE_KERNEL_ERROR_UNKNOWN_EVFID) {
            char err_msg[128];
            snprintf(err_msg, sizeof(err_msg), "[GameDiaryPPSSPP] Warning: sceKernelDeleteEventFlag failed: 0x%08X\n", (unsigned int)evf_res);
            tracker_log(err_msg);
            return evf_res;
        }
        g_evid = -1;
    }

    tracker_log("[GameDiaryPPSSPP] module_stop() completed safely.\n");
    return 0;
}

#ifndef TESTING
// Minimal exit handler required by newlib libc when building PRX with -nostartfiles
void _exit(int status) {
    (void)status;
    while (1) {
        sceKernelDelayThread(1000000);
    }
}
#else
/* Testing helper exports */
void main_test_set_thid(SceUID thid) { g_thid = thid; }
SceUID main_test_get_thid(void) { return g_thid; }
void main_test_set_evid(SceUID evid) { g_evid = evid; }
SceUID main_test_get_evid(void) { return g_evid; }
void main_test_set_running(int r) { g_running = r; }
int main_test_get_running(void) { return g_running; }
TrackerCore *main_test_get_tracker(void) { return &g_tracker; }
int main_test_wait_tick_or_stop(SceUInt usec) { return tracker_wait_tick_or_stop(usec); }
SceUInt main_test_compute_adaptive_wait_us(double speed_ratio, int ui_urgent) {
    return compute_adaptive_wait_us(speed_ratio, ui_urgent);
}
int main_test_tracker_thread_entry(SceSize args, void *argp) { return tracker_thread_entry(args, argp); }
int main_test_get_shutdown_status(void) { return g_shutdown_status; }
void main_test_set_shutdown_status(int s) { g_shutdown_status = s; }
int main_test_get_runtime_state(void) { return (int)s_runtime_state; }
void main_test_set_runtime_state(int st) { s_runtime_state = (TrackerRuntimeState)st; }
int main_test_get_dirty_compensation(void) { return s_dirty_compensation_needed; }
void main_test_set_dirty_compensation(int c) { s_dirty_compensation_needed = c; }
void main_test_set_boot_osd_pending(int p) { s_boot_osd_pending = p; }
int  main_test_get_boot_osd_pending(void) { return s_boot_osd_pending; }
void main_test_set_load_state_osd_pending(int p) { s_load_state_osd_pending = p; }
int  main_test_get_load_state_osd_pending(void) { return s_load_state_osd_pending; }
void main_test_set_error_cause(int c) { s_error_cause = (TrackerErrorCause)c; }
int  main_test_get_error_cause(void) { return (int)s_error_cause; }
void main_test_evaluate_boot_state(const DetectedGameInfo *info) { evaluate_boot_tracking_state(info); }
void main_test_handle_hotkey_toggle(const DetectedGameInfo *info) { handle_hotkey_toggle(info); }
int  main_test_reconcile_with_disk(const DetectedGameInfo *info) { return reconcile_tracker_with_disk(info); }
void main_test_process_hook_and_auto_osd(const DetectedGameInfo *info, int hook_res, u32 now_ms, u32 *last_tick_ms) {
    process_hook_and_auto_osd(info, hook_res, now_ms, last_tick_ms);
}
int main_test_poll_and_switch_game(DetectedGameInfo *info, GameProbeFingerprint *fp, DetectedGameInfo *cand,
                                   int *hits, int hook_res, u32 now_ms, u32 *last_tick_ms) {
    GameSwitchMonitor mon;
    mon.fingerprint = *fp;
    mon.candidate = *cand;
    mon.candidate_hits = *hits;
    int res = poll_and_handle_game_switch(info, &mon, hook_res, now_ms, last_tick_ms);
    *fp = mon.fingerprint;
    *cand = mon.candidate;
    *hits = mon.candidate_hits;
    return res;
}
#endif
