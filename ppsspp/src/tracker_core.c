/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Production Tracker Core Implementation
 * -------------------------------------------------------------
 */

#include "tracker_core.h"
#include "tracker_db.h"
#include "recovery_manager.h"
#include "journal_migrator.h"
#include "journal_consolidator.h"
#include "rollback_reconciler.h"
#include "clock_provider.h"
#include "common/storage.h"
#include "common/utils.h"
#include "common/models.h"
#include "common/db_schema.h"
#include "icon_capture.h"
#include "plugin_config.h"
#include <string.h>
#include <stdio.h>

static int tracker_is_later_calendar_date(const HostWallTime *w, u16 sy, u8 sm, u8 sd) {
    if (!w || !w->is_valid) return 0;
    if (w->year != sy) return (w->year > sy) ? 1 : 0;
    if (w->month != sm) return (w->month > sm) ? 1 : 0;
    return (w->day > sd) ? 1 : 0;
}

static u32 tracker_max_persisted_session_ts(const char *db_dir) {
    if (!db_dir || db_dir[0] == '\0') return 0;
    char spath[280];
    snprintf(spath, sizeof(spath), "%s/sessions.dat", db_dir);
    SceUID fd = sceIoOpen(spath, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;

    u32 max_ts = 0;
    SessionEntry entries[32];
    int rd;
    while ((rd = sceIoRead(fd, entries, sizeof(entries))) > 0) {
        int count = rd / (int)sizeof(SessionEntry);
        for (int i = 0; i < count; i++) {
            if (entries[i].timestamp > max_ts) {
                max_ts = entries[i].timestamp;
            }
        }
        if (rd < (int)sizeof(entries)) break;
    }
    sceIoClose(fd);
    return max_ts;
}

static void tracker_sync_last_recorded_ts(TrackerCore *core) {
    u32 persisted_max = tracker_max_persisted_session_ts(core->db_dir);
    if (persisted_max > core->last_recorded_session_ts) {
        core->last_recorded_session_ts = persisted_max;
    }
}

static void tracker_set_session_civil_start(TrackerCore *core, const HostWallTime *wall) {
    if (!core || !wall || !wall->is_valid) return;
    u32 now_ts = clock_provider_wall_to_unix_ts(wall);
    if (now_ts <= core->last_recorded_session_ts) {
        now_ts = core->last_recorded_session_ts + 1;
    }
    core->session_start_ts = now_ts;
    core->last_recorded_session_ts = now_ts;
    core->session_wall_year = wall->year;
    core->session_wall_month = wall->month;
    core->session_wall_day = wall->day;
    core->session_wall_valid = 1;
}

static void tracker_clear_session_civil_start(TrackerCore *core) {
    if (!core) return;
    core->session_start_ts = 0;
    core->session_wall_year = 0;
    core->session_wall_month = 0;
    core->session_wall_day = 0;
    core->session_wall_valid = 0;
}

static int tracker_perform_day_rollover(TrackerCore *core, const HostWallTime *wall) {
    if (!core || !wall || !wall->is_valid) return 0;

    /*
     * Only treat the session as having persisted identity if either:
     *  - It already has a SessionEntry in sessions.dat (current_session_offset != -1), OR
     *  - At least one slice was already flushed to jrn_*.dat for this session_id
     *    (session_accumulated_credited_s > 0).
     * Otherwise (T-B5-01: unpersisted in both journal and sessions.dat), update
     * session_start_ts and session_wall_* in place without fragmenting.
     */
    int has_persisted_identity = (core->current_session_offset != -1 ||
                                  core->session_accumulated_credited_s > 0);
    if (has_persisted_identity) {
        if (core->slice_accumulated_credited_s > 0) {
            tracker_core_flush(core);
        }
        u32 total_day_s = core->session_total_seconds + core->canonical_pending_seconds;
        if (total_day_s > 0) {
            core->session_total_seconds = total_day_s;
            storage_log_session(core->current_game_uid, core->session_total_seconds,
                                core->session_start_ts, &core->current_session_offset);
            sceIoSync("ms0:", 0);
        }
        if (session_manager_next_session(&core->session_ctx) == GDIARY_OK) {
            core->session_accumulated_credited_s = 0;
        }
        core->current_session_offset = -1;
        core->session_total_seconds = 0;
        core->canonical_pending_seconds = 0;
        core->slice_accumulated_credited_s = 0;
        core->ticks_since_last_flush = 0;
    }

    tracker_set_session_civil_start(core, wall);
    return has_persisted_identity;
}

int tracker_core_close_active_game(TrackerCore *core) {
    if (!core || !core->is_initialized) return GDIARY_ERR_NOT_INITIALIZED;
    if (!core->is_game_active) return GDIARY_OK;

    int res = GDIARY_OK;
    if (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NEED_FLUSH ||
        (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NONE && core->slice_accumulated_credited_s > 0)) {
        int fres = tracker_core_flush(core);
        if (fres != GDIARY_OK) res = fres;
    }
    if (core->canonical_pending_seconds > 0 &&
        (core->session_total_seconds >= 60 || core->current_session_offset != -1)) {
        core->session_total_seconds += core->canonical_pending_seconds;
        int sres = storage_log_session(core->current_game_uid, core->session_total_seconds,
                                       core->session_start_ts, &core->current_session_offset);
        if (sres != GDIARY_OK && res == GDIARY_OK) res = sres;
        sceIoSync("ms0:", 0);
        core->canonical_pending_seconds = 0;
    }
    if (core->engine.is_open) {
        journal_engine_close(&core->engine);
    }
    core->is_game_active = 0;
    core->current_disc_id[0] = '\0';
    return res;
}

int tracker_core_attach_game(TrackerCore *core, const DetectedGameInfo *info) {
    if (!core || !core->is_initialized || !info || !info->is_identified) {
        return GDIARY_ERR_INVALID_ARG;
    }

    /* If already active with the same game, just resume if paused */
    if (core->is_game_active && strcmp(core->current_disc_id, info->game_id) == 0) {
        if (core->is_paused) {
            tracker_core_resume(core);
        }
        return GDIARY_OK;
    }

    /* If a different game was active, flush and close previous game first */
    if (core->is_game_active) {
        int cres = tracker_core_close_active_game(core);
        if (cres != GDIARY_OK) {
            return cres;
        }
    }

    /* Base storage path is parent of db_dir, i.e., ms0:/PSP/COMMON/GameDiary */
    char base_storage_dir[160];
    strncpy(base_storage_dir, core->db_dir, sizeof(base_storage_dir) - 1);
    base_storage_dir[sizeof(base_storage_dir) - 1] = '\0';
    char *last_slash = strrchr(base_storage_dir, '/');
    if (last_slash && strcmp(last_slash, "/db") == 0) {
        *last_slash = '\0';
    }
    storage_init(base_storage_dir);

    GameMetadata meta;
    memset(&meta, 0, sizeof(meta));
    strncpy(meta.game_id, info->game_id, sizeof(meta.game_id) - 1);
    strncpy(meta.game_name, info->game_title, sizeof(meta.game_name) - 1);
    strncpy(meta.apitype_str, "0x120", sizeof(meta.apitype_str) - 1);
    meta.category = CAT_PSP;
    if (strcmp(info->category, "ME") == 0) {
        meta.category = CAT_PS1;
    } else if (strncmp(info->game_id, "HBX", 3) == 0 || strcmp(info->category, "MG") == 0 || strcmp(info->category, "MS") == 0) {
        meta.category = CAT_HOMEBREW;
    }
    if (info->found_pbp_path[0] != '\0') {
        strncpy(meta.file_path, info->found_pbp_path, sizeof(meta.file_path) - 1);
    } else {
        strncpy(meta.file_path, "disc0:/PSP_GAME/SYSDIR/BOOT.BIN", sizeof(meta.file_path) - 1);
    }

    u32 uid = 0;
    if (storage_get_or_create_game(&meta, &uid) == 0 && uid > 0) {
        core->current_game_uid = uid;
    } else {
        core->current_game_uid = 1;
    }

    /* Capture game icon (e.g. disc0:/PSP_GAME/ICON0.PNG) if enabled in plugin.dat and not already saved */
    if (plugin_config_get()->icon_enabled) {
        char icons_dir[256];
        snprintf(icons_dir, sizeof(icons_dir), "%s/icons", base_storage_dir);
        ppsspp_capture_icon(info->game_id, meta.category, icons_dir, meta.file_path);
    }

    char jpath[280];
    snprintf(jpath, sizeof(jpath), "%s/jrn_%s.dat", core->journals_dir, info->game_id);
    int jres = journal_engine_open(&core->engine, jpath);
    if (jres != GDIARY_OK || !core->engine.is_open) {
        core->is_game_active = 0;
        core->current_disc_id[0] = '\0';
        return GDIARY_ERR_IO;
    }

    /* Allocate fresh session_id on game switch in the same boot, or reconcile if B1 triggered */
    int inter_res = session_manager_reconcile_restored_run(&core->session_ctx);
    if (inter_res > 0) {
        core->inter_session_rollback_pending = 1;
    } else if (core->has_attached_once) {
        int nres = session_manager_next_session(&core->session_ctx);
        if (nres != GDIARY_OK) {
            journal_engine_close(&core->engine);
            core->is_game_active = 0;
            core->is_paused = 1;
            core->current_disc_id[0] = '\0';
            return nres;
        }
        core->inter_session_rollback_pending = 0;
    } else {
        core->inter_session_rollback_pending = 0;
    }

    if (!core->session_ctx.is_degraded && core->session_ctx.run_nonce != 0 &&
        (inter_res > 0 || core->has_attached_once)) {
        core->runtime_tick_seq++;
        RuntimeMarker sw_marker;
        memset(&sw_marker, 0, sizeof(sw_marker));
        sw_marker.run_nonce = core->session_ctx.run_nonce;
        sw_marker.runtime_tick_seq = core->runtime_tick_seq;
        sw_marker.session_id = core->session_ctx.session_id;
        if (runtime_marker_write(core->db_dir, &sw_marker) != GDIARY_OK) {
            core->runtime_marker_unhealthy = 1;
        } else {
            core->runtime_marker_unhealthy = 0;
        }
    }

    strncpy(core->current_disc_id, info->game_id, sizeof(core->current_disc_id) - 1);
    core->current_disc_id[sizeof(core->current_disc_id) - 1] = '\0';
    core->is_game_active = 1;
    core->has_attached_once = 1;
    core->mem_seq = core->engine.disk_tail_seq;
    core->current_session_offset = -1;
    core->session_total_seconds = 0;
    core->canonical_pending_seconds = 0;
    core->session_accumulated_credited_s = 0;
    core->slice_accumulated_credited_s = 0;
    core->slice_accumulated_discarded_s = 0;
    core->slice_accumulated_indet_s = 0;
    core->ticks_since_last_flush = 0;
    core->rollback_reconcile_state = ROLLBACK_RECONCILE_NONE;

    /* Re-anchor clock filter and initialize civil session start from HostWallTime */
    clock_filter_init(&core->filter);
    HostWallTime wall;
    clock_provider_probe_wall_time(&wall);
    VirtualEmuTime emu;
    clock_provider_get_emu_time(&emu);

    tracker_sync_last_recorded_ts(core);
    if (wall.is_valid) {
        tracker_set_session_civil_start(core, &wall);
    } else {
        /* HostWallTime unavailable: wait for recovery without mixing MIPS RTC */
        tracker_clear_session_civil_start(core);
    }

    core->filter.last_emu_time_us = emu.emu_time_us;
    if (wall.is_valid) {
        core->filter.last_host_us = wall.epoch_sec * 1000000ULL +
                                      (u64)((wall.microsecond < 1000000U) ? wall.microsecond : 0U);
        core->filter.last_host_epoch = wall.epoch_sec;
        core->filter.last_wall_time = wall;
        core->filter.recovery_samples = 1;
    } else {
        core->filter.recovery_samples = 0;
    }
    core->filter.is_initialized = 0;
    core->filter.state = CLOCK_STATE_BOOT_STABILIZING;
    core->last_seen_emu = emu.emu_time_us;

    core->is_paused = 0;
    return GDIARY_OK;
}

void tracker_core_reconcile_force_pause(TrackerCore *core) {
    if (!core) return;

    /* Zero/discard in-memory accumulators without any write I/O */
    core->slice_accumulated_credited_s = 0;
    core->slice_accumulated_discarded_s = 0;
    core->slice_accumulated_indet_s = 0;
    core->canonical_pending_seconds = 0;
    core->ticks_since_last_flush = 0;

    /* Re-anchor clock filter to prevent phantom elapsed time */
    HostWallTime wall;
    clock_provider_get_wall_time(&wall);
    VirtualEmuTime emu;
    clock_provider_get_emu_time(&emu);

    core->filter.last_emu_time_us = emu.emu_time_us;
    if (wall.is_valid) {
        core->filter.last_host_us = wall.epoch_sec * 1000000ULL +
                                      (u64)((wall.microsecond < 1000000U) ? wall.microsecond : 0U);
        core->filter.last_host_epoch = wall.epoch_sec;
        core->filter.last_wall_time = wall;
        core->filter.recovery_samples = 2;
        core->filter.is_initialized = 1;
        core->filter.state = CLOCK_STATE_ACTIVE_NOMINAL;
    } else {
        core->filter.recovery_samples = 0;
        core->filter.state = CLOCK_STATE_CLOCK_SOURCE_ERROR;
    }
    core->filter.pending_stall_us = 0;
    core->filter.pending_stall_emu_us = 0;
    core->filter.pending_stall_ratio = 0.0;
    core->filter.consecutive_regressions = 0;
    core->last_seen_emu = emu.emu_time_us;

    core->is_paused = 1;
}

int tracker_core_init_ex(TrackerCore *core, const char *db_dir, const char *journals_dir, int skip_boot_recovery) {
    if (!core) return GDIARY_ERR_INVALID_ARG;
    memset(core, 0, sizeof(TrackerCore));

    const char *db = (db_dir && db_dir[0] != '\0') ? db_dir : "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = (journals_dir && journals_dir[0] != '\0') ? journals_dir : "ms0:/PSP/COMMON/GameDiary/db/journals";

    strncpy(core->db_dir, db, sizeof(core->db_dir) - 1);
    strncpy(core->journals_dir, jr, sizeof(core->journals_dir) - 1);

    sceIoMkdir("ms0:/PSP/COMMON", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary", 0777);
    sceIoMkdir(core->db_dir, 0777);
    sceIoMkdir(core->journals_dir, 0777);

    /* 1. Recovery on boot (skipped if caller such as main.c already executed it) */
    if (!skip_boot_recovery) {
        RecoveryResult rec_res;
        int rec_ret = recovery_manager_check_and_recover(core->db_dir, core->journals_dir, &rec_res);
        if (rec_ret != GDIARY_OK || rec_res.status == RECOVERY_FAILED) {
            core->is_initialized = 0;
            core->is_paused = 1;
            return (rec_ret != GDIARY_OK) ? rec_ret : GDIARY_ERR_IO;
        }
    }

    /* 2. Migration check and execution if legacy journal exists */
    char legacy_path[280];
    char receipt_path[280];
    snprintf(legacy_path, sizeof(legacy_path), "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_live_journal.dat");
    snprintf(receipt_path, sizeof(receipt_path), "%s/migration.receipt", core->db_dir);

    if (journal_migrator_check_needed(legacy_path, receipt_path)) {
        MigrationReceipt receipt;
        journal_migrator_run(legacy_path, core->journals_dir, receipt_path, &receipt);
    }

    /* 3. Pending journal consolidation (B3) BEFORE opening any live journal */
    if (journal_consolidator_has_pending_work(core->db_dir, core->journals_dir) > 0) {
        ConsolidatorContext cctx;
        if (journal_consolidator_init(&cctx, core->db_dir, core->journals_dir) == GDIARY_OK) {
            journal_consolidator_run(&cctx);
        }
    }

    /* 4. Session initialization */
    char counter_path[280];
    snprintf(counter_path, sizeof(counter_path), "%s/session_counter.dat", core->db_dir);
    session_manager_init(&core->session_ctx, counter_path);

    /* 4b. Initialize monotonic runtime progression marker AFTER session_manager_init (B6) */
    core->runtime_tick_seq = 1;
    core->runtime_marker_unhealthy = 0;
    if (!core->session_ctx.is_degraded && core->session_ctx.run_nonce != 0) {
        RuntimeMarker init_marker;
        memset(&init_marker, 0, sizeof(init_marker));
        init_marker.run_nonce = core->session_ctx.run_nonce;
        init_marker.runtime_tick_seq = core->runtime_tick_seq;
        init_marker.session_id = core->session_ctx.session_id;
        if (runtime_marker_write(core->db_dir, &init_marker) != GDIARY_OK) {
            core->runtime_marker_unhealthy = 1;
        }
    }

    /* 5. Clock filter initialization */
    clock_filter_init(&core->filter);

    core->is_initialized = 1;

    /* 6. Game detection (only attach if game detected and not blocked in tracker.dat) */
    DetectedGameInfo info;
    if (game_detector_identify_from_file(NULL, &info) == GDIARY_OK && info.is_identified) {
        if (tracker_db_query(info.game_id) != TRACKER_DB_STATE_BLOCKED) {
            tracker_core_attach_game(core, &info);
        } else {
            core->is_paused = 1;
        }
    }

    return GDIARY_OK;
}

int tracker_core_init(TrackerCore *core, const char *db_dir, const char *journals_dir) {
    return tracker_core_init_ex(core, db_dir, journals_dir, 0);
}

int tracker_core_flush(TrackerCore *core) {
    if (!core || !core->is_initialized || !core->is_game_active) {
        return GDIARY_ERR_INVALID_ARG;
    }

    if (!core->engine.is_open) {
        return GDIARY_ERR_IO;
    }

    VirtualEmuTime emu;
    u64 cur_emu_time = 0;
    if (clock_provider_get_emu_time(&emu) == GDIARY_OK) {
        cur_emu_time = emu.emu_time_us;
    }

    /* Reconcile rollback before writing */
    ReconciliationPlan plan;
    memset(&plan, 0, sizeof(plan));
    rollback_reconciler_evaluate(&core->mem_seq, &core->engine, &core->session_ctx,
                                 cur_emu_time, &core->last_seen_emu, &plan);

    JournalRecordV2 rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq_num = plan.target_seq;
    rec.restored_from_seq = plan.restored_from_seq;
    rec.flags = plan.reconciliation_flags;
    rec.emu_time_us = cur_emu_time;

    rec.session_id = core->session_ctx.session_id;
    rec.session_start_ts = core->session_start_ts;
    rec.slice_duration_s = core->slice_accumulated_credited_s;
    rec.session_duration_s = (u32)(core->session_accumulated_credited_s + core->slice_accumulated_credited_s);

    HostWallTime wall;
    if (clock_provider_get_wall_time(&wall) == GDIARY_OK && wall.is_valid) {
        rec.wall_year = wall.year;
        rec.wall_month = wall.month;
        rec.wall_day = wall.day;
        rec.wall_hour = wall.hour;
        rec.wall_minute = wall.minute;
        rec.wall_second = wall.second;
        rec.wall_status = 0x01;
    } else {
        rec.wall_status = 0x02; /* Wall clock unavailable */
    }

    /* Check for inter-session rollback */
    if (core->inter_session_rollback_pending ||
        session_manager_is_restored_from_different_run(&core->session_ctx)) {
        rec.flags |= JRNL_FLAG_INTER_SESSION_REC;
    }

    int res = persistence_manager_commit_record(&core->engine, &core->mem_seq, &rec, &core->persistence_stats);
    if (res == GDIARY_OK) {
        core->session_accumulated_credited_s += core->slice_accumulated_credited_s;
        core->slice_accumulated_credited_s = 0;
        core->slice_accumulated_discarded_s = 0;
        core->slice_accumulated_indet_s = 0;
        core->ticks_since_last_flush = 0;
        core->inter_session_rollback_pending = 0;
        core->rollback_reconcile_state = ROLLBACK_RECONCILE_NONE;
    }

    return res;
}

int tracker_core_pause(TrackerCore *core) {
    if (!core || !core->is_initialized) return GDIARY_ERR_NOT_INITIALIZED;
    if (core->is_paused) return GDIARY_OK;

    /* Flush pending slice or NEED_FLUSH reconciliation marker before entering paused state (never in NEED_SID) */
    if (core->is_game_active &&
        (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NEED_FLUSH ||
         (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NONE && core->slice_accumulated_credited_s > 0))) {
        tracker_core_flush(core);
    }
    if (core->is_game_active && core->canonical_pending_seconds > 0) {
        if (core->session_total_seconds >= 60 || core->current_session_offset != -1) {
            core->session_total_seconds += core->canonical_pending_seconds;
            storage_log_session(core->current_game_uid, core->session_total_seconds,
                                core->session_start_ts, &core->current_session_offset);
            sceIoSync("ms0:", 0);
            core->canonical_pending_seconds = 0;
        }
    }

    core->is_paused = 1;
    return GDIARY_OK;
}

int tracker_core_resume(TrackerCore *core) {
    if (!core || !core->is_initialized) return GDIARY_ERR_NOT_INITIALIZED;
    if (!core->is_paused) return GDIARY_OK;

    if (core->is_game_active) {
        /* Re-anchor clock filter baselines to prevent elapsed pause interval from being credited */
        HostWallTime wall;
        clock_provider_probe_wall_time(&wall);
        VirtualEmuTime emu;
        clock_provider_get_emu_time(&emu);

        /* Midnight rollover check while paused (strictly using HostWallTime; no MIPS fallback) */
        if (wall.is_valid) {
            if (!core->session_wall_valid) {
                tracker_sync_last_recorded_ts(core);
                tracker_set_session_civil_start(core, &wall);
            } else if (tracker_is_later_calendar_date(&wall, core->session_wall_year,
                                                      core->session_wall_month, core->session_wall_day)) {
                tracker_perform_day_rollover(core, &wall);
            }
        }

        core->filter.last_emu_time_us = emu.emu_time_us;
        if (wall.is_valid) {
            core->filter.last_host_us = wall.epoch_sec * 1000000ULL +
                                          (u64)((wall.microsecond < 1000000U) ? wall.microsecond : 0U);
            core->filter.last_host_epoch = wall.epoch_sec;
            core->filter.last_wall_time = wall;
            core->filter.recovery_samples = 2;
            core->filter.is_initialized = 1;
            core->filter.state = CLOCK_STATE_ACTIVE_NOMINAL;
        } else {
            core->filter.recovery_samples = 0;
            core->filter.state = CLOCK_STATE_CLOCK_SOURCE_ERROR;
        }
        core->filter.pending_stall_us = 0;
        core->filter.pending_stall_emu_us = 0;
        core->filter.pending_stall_ratio = 0.0;
        core->filter.consecutive_regressions = 0;
        core->last_seen_emu = emu.emu_time_us;
    }

    core->is_paused = 0;
    return GDIARY_OK;
}

int tracker_core_tick(TrackerCore *core) {
    if (!core || !core->is_initialized) return GDIARY_ERR_NOT_INITIALIZED;
    if (core->is_paused) return GDIARY_OK;

    if (!core->is_game_active) {
        DetectedGameInfo info;
        if (game_detector_identify_from_file(NULL, &info) == GDIARY_OK && info.is_identified) {
            if (tracker_db_query(info.game_id) != TRACKER_DB_STATE_BLOCKED) {
                int ares = tracker_core_attach_game(core, &info);
                if (ares != GDIARY_OK) {
                    return ares;
                }
            } else {
                return GDIARY_OK;
            }
        } else {
            return GDIARY_OK;
        }
    }

    /* Check for physical disk tail vs in-memory sequence (Load State detection) */
    int rollback_detected = 0;
    if (core->is_game_active && core->engine.is_open && core->engine.fd >= 0) {
        SceOff sz = sceIoLseek(core->engine.fd, 0, PSP_SEEK_END);
        if (sz > 0) {
            u64 phys_records = (u64)(sz / 64ULL);
            if (phys_records > core->mem_seq) {
                /* Validate actual tail record on disk to ignore torn writes or corrupt tail */
                journal_engine_scan_and_recover_tail(&core->engine);
                if (core->engine.disk_tail_seq > core->mem_seq) {
                    rollback_detected = 1;
                }
            }
        }
    }

    u32 pre_reconcile_nonce = core->session_ctx.run_nonce;
    int inter_session_reconciled = 0;
    if (session_manager_reconcile_restored_run(&core->session_ctx) > 0) {
        core->inter_session_rollback_pending = 1;
        inter_session_reconciled = 1;
        rollback_detected = 1;
    }

    /* B6: Intra-boot runtime marker check (covers intra-slice Load State when mem_seq == disk_tail_seq) */
    int intra_boot_marker_rollback = 0;
    u64 marker_disk_seq = 0;
    int marker_read_failed = 0;
    if (!core->session_ctx.is_degraded && pre_reconcile_nonce != 0) {
        RuntimeMarker disk_marker;
        int mres = runtime_marker_read(core->db_dir, &disk_marker);
        if (mres == GDIARY_OK) {
            if (disk_marker.run_nonce == pre_reconcile_nonce) {
                if (core->runtime_marker_unhealthy &&
                    disk_marker.runtime_tick_seq == core->runtime_tick_seq + 1ULL) {
                    /* Interrupted sync from our own prior attempt: realign without false rollback */
                    core->runtime_tick_seq = disk_marker.runtime_tick_seq;
                } else if (disk_marker.runtime_tick_seq > core->runtime_tick_seq) {
                    marker_disk_seq = disk_marker.runtime_tick_seq;
                    if (!inter_session_reconciled) {
                        rollback_detected = 1;
                        intra_boot_marker_rollback = 1;
                    }
                } else if (disk_marker.runtime_tick_seq < core->runtime_tick_seq) {
                    /* Disk fell behind RAM without confirmed recovery: fail-closed until re-persisted */
                    core->runtime_marker_unhealthy = 1;
                }
            }
        } else {
            /* Missing/corrupt/unreadable marker: do NOT invent rollback, enforce fail-closed recovery */
            marker_read_failed = 1;
            core->runtime_marker_unhealthy = 1;
        }
    }
    (void)marker_read_failed;

    HostWallTime wall;
    clock_provider_probe_wall_time(&wall);

    VirtualEmuTime emu;
    clock_provider_get_emu_time(&emu);

    if (rollback_detected) {
        int had_persisted_identity = (core->mem_seq > 0 ||
                                      core->engine.disk_tail_seq > 0 ||
                                      core->current_session_offset != -1 ||
                                      core->session_accumulated_credited_s > 0);
        /* Rollback occurred: decouple session and reset all pre-rollback RAM accumulators */
        core->current_session_offset = -1;
        core->session_total_seconds = 0;
        core->canonical_pending_seconds = 0;
        core->session_accumulated_credited_s = 0;
        core->slice_accumulated_credited_s = 0;
        core->slice_accumulated_discarded_s = 0;
        core->slice_accumulated_indet_s = 0;
        core->ticks_since_last_flush = 0;

        if ((intra_boot_marker_rollback || inter_session_reconciled) && marker_disk_seq > core->runtime_tick_seq) {
            core->runtime_tick_seq = marker_disk_seq;
        }
        tracker_sync_last_recorded_ts(core);
        if (wall.is_valid) {
            tracker_set_session_civil_start(core, &wall);
        } else {
            tracker_clear_session_civil_start(core);
        }

        if (!inter_session_reconciled && had_persisted_identity) {
            if (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NONE) {
                core->rollback_reconcile_state = ROLLBACK_RECONCILE_NEED_SID;
            }
        } else if (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NONE) {
            core->rollback_reconcile_state = ROLLBACK_RECONCILE_NEED_FLUSH;
        }
    } else if (wall.is_valid && !core->session_wall_valid) {
        /* Lazy initialization when HostWallTime recovers after attach/rollback failure */
        tracker_sync_last_recorded_ts(core);
        tracker_set_session_civil_start(core, &wall);
    }

    if (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NEED_SID) {
        u64 old_sid = core->session_ctx.session_id;
        int old_degraded = core->session_ctx.is_degraded;
        if (session_manager_next_session(&core->session_ctx) == GDIARY_OK) {
            core->rollback_reconcile_state = ROLLBACK_RECONCILE_NEED_FLUSH;
        } else {
            core->session_ctx.session_id = old_sid;
            core->session_ctx.is_degraded = old_degraded;
        }
    }

    int was_marker_unhealthy = core->runtime_marker_unhealthy;

    /* Advance and persist monotonic runtime marker BEFORE allowing credit (fail-closed policy) */
    if (!core->session_ctx.is_degraded && core->session_ctx.run_nonce != 0) {
        u64 next_seq = core->runtime_tick_seq + 1;
        RuntimeMarker cur_marker;
        memset(&cur_marker, 0, sizeof(cur_marker));
        cur_marker.run_nonce = core->session_ctx.run_nonce;
        cur_marker.runtime_tick_seq = next_seq;
        cur_marker.session_id = core->session_ctx.session_id;
        if (runtime_marker_write(core->db_dir, &cur_marker) == GDIARY_OK) {
            core->runtime_tick_seq = next_seq;
            core->runtime_marker_unhealthy = 0;
        } else {
            core->runtime_marker_unhealthy = 1;
        }
    }

    ClockFilterOutput sample;
    int filter_res = clock_filter_process_tick(&core->filter, &wall, &emu, rollback_detected, &sample);

    /* Fail-closed: block time credit while runtime marker is unhealthy, on recovery tick, or while rollback reconcile is pending */
    if (core->runtime_marker_unhealthy || was_marker_unhealthy ||
        core->rollback_reconcile_state != ROLLBACK_RECONCILE_NONE) {
        if (filter_res == GDIARY_OK) {
            sample.credited_duration_s = 0;
        }
    }
    if (filter_res == GDIARY_OK) {
        core->slice_accumulated_credited_s += sample.credited_duration_s;
        core->slice_accumulated_discarded_s += sample.discarded_duration_s;
        core->slice_accumulated_indet_s += sample.indeterminate_duration_s;

        if (sample.credited_duration_s > 0) {
            if (wall.is_valid && core->session_wall_valid &&
                tracker_is_later_calendar_date(&wall, core->session_wall_year,
                                               core->session_wall_month, core->session_wall_day)) {
                if (!tracker_perform_day_rollover(core, &wall)) {
                    core->canonical_pending_seconds += sample.credited_duration_s;
                }
            } else {
                core->canonical_pending_seconds += sample.credited_duration_s;
            }

            if (core->canonical_pending_seconds >= 60) {
                core->session_total_seconds += core->canonical_pending_seconds;
                storage_log_session(core->current_game_uid, core->session_total_seconds,
                                    core->session_start_ts, &core->current_session_offset);
                sceIoSync("ms0:", 0);
                core->canonical_pending_seconds = 0;
            }
        }
    }

    core->ticks_since_last_flush++;

    /* Flush condition: NEED_FLUSH pending, or 30s credited / rollback detected when NONE */
    if (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NEED_FLUSH) {
        return tracker_core_flush(core);
    }
    if (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NONE &&
        (core->slice_accumulated_credited_s >= TRACKER_SLICE_INTERVAL_SECONDS ||
         sample.current_state == CLOCK_STATE_ROLLBACK_DETECTED)) {
        return tracker_core_flush(core);
    }

    return GDIARY_OK;
}

int tracker_core_shutdown(TrackerCore *core) {
    if (!core || !core->is_initialized) return GDIARY_ERR_NOT_INITIALIZED;

    int res = GDIARY_OK;

    if (core->is_game_active &&
        (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NEED_FLUSH ||
         (core->rollback_reconcile_state == ROLLBACK_RECONCILE_NONE && core->slice_accumulated_credited_s > 0))) {
        int flush_res = tracker_core_flush(core);
        if (flush_res != GDIARY_OK && res == GDIARY_OK) {
            res = flush_res;
        }
    }

    if (core->is_game_active) {
        if (core->canonical_pending_seconds > 0 &&
            (core->session_total_seconds >= 60 || core->current_session_offset != -1)) {
            core->session_total_seconds += core->canonical_pending_seconds;
            int log_res = storage_log_session(core->current_game_uid, core->session_total_seconds,
                                              core->session_start_ts, &core->current_session_offset);
            if (log_res != GDIARY_OK && res == GDIARY_OK) {
                res = log_res;
            }
            sceIoSync("ms0:", 0);
            core->canonical_pending_seconds = 0;
        }
    }

    if (core->is_game_active && core->engine.is_open) {
        journal_engine_close(&core->engine);
    }

    /* Trigger consolidation on shutdown only if a game was active */
    if (core->is_game_active) {
        ConsolidatorContext cctx;
        int init_res = journal_consolidator_init(&cctx, core->db_dir, core->journals_dir);
        if (init_res == GDIARY_OK) {
            int run_res = journal_consolidator_run(&cctx);
            if (run_res != GDIARY_OK && res == GDIARY_OK) {
                res = run_res;
            }
        } else if (res == GDIARY_OK) {
            res = init_res;
        }
    }

    core->is_initialized = 0;
    core->is_game_active = 0;
    return res;
}
