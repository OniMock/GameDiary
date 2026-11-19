/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Production Tracker Core Implementation
 * -------------------------------------------------------------
 */

#include "tracker_core.h"
#include "recovery_manager.h"
#include "journal_migrator.h"
#include "journal_consolidator.h"
#include "rollback_reconciler.h"
#include "clock_provider.h"
#include <string.h>
#include <stdio.h>

int tracker_core_init(TrackerCore *core, const char *db_dir, const char *journals_dir) {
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

    /* 1. Recovery on boot */
    RecoveryResult rec_res;
    recovery_manager_check_and_recover(core->db_dir, core->journals_dir, &rec_res);

    /* 2. Migration check and execution if legacy journal exists */
    char legacy_path[280];
    char receipt_path[280];
    snprintf(legacy_path, sizeof(legacy_path), "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_live_journal.dat");
    snprintf(receipt_path, sizeof(receipt_path), "%s/migration.receipt", core->db_dir);

    if (journal_migrator_check_needed(legacy_path, receipt_path)) {
        MigrationReceipt receipt;
        journal_migrator_run(legacy_path, core->journals_dir, receipt_path, &receipt);
    }

    /* 3. Session initialization */
    char counter_path[280];
    snprintf(counter_path, sizeof(counter_path), "%s/session_counter.dat", core->db_dir);
    session_manager_init(&core->session_ctx, counter_path);

    /* 4. Clock filter initialization */
    clock_filter_init(&core->filter);

    /* 5. Game detection */
    DetectedGameInfo info;
    if (game_detector_identify_from_file(NULL, &info) == GDIARY_OK && info.is_identified) {
        strncpy(core->current_disc_id, info.game_id, sizeof(core->current_disc_id) - 1);
        core->current_game_uid = info.game_uid;
        core->is_game_active = 1;
        char jpath[280];
        snprintf(jpath, sizeof(jpath), "%s/jrn_%s.dat", core->journals_dir, info.game_id);
        journal_engine_open(&core->engine, jpath);
        core->mem_seq = core->engine.disk_tail_seq;
    }

    core->is_initialized = 1;
    return GDIARY_OK;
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
    if (session_manager_is_restored_from_different_run(&core->session_ctx)) {
        rec.flags |= JRNL_FLAG_INTER_SESSION_REC;
    }

    int res = persistence_manager_commit_record(&core->engine, &core->mem_seq, &rec, &core->persistence_stats);
    if (res == GDIARY_OK) {
        core->session_accumulated_credited_s += core->slice_accumulated_credited_s;
        core->slice_accumulated_credited_s = 0;
        core->slice_accumulated_discarded_s = 0;
        core->slice_accumulated_indet_s = 0;
        core->ticks_since_last_flush = 0;
    }

    return res;
}

int tracker_core_tick(TrackerCore *core) {
    if (!core || !core->is_initialized) return GDIARY_ERR_NOT_INITIALIZED;

    if (!core->is_game_active) {
        DetectedGameInfo info;
        if (game_detector_identify_from_file(NULL, &info) == GDIARY_OK && info.is_identified) {
            strncpy(core->current_disc_id, info.game_id, sizeof(core->current_disc_id) - 1);
            core->current_game_uid = info.game_uid;
            core->is_game_active = 1;
            char jpath[280];
            snprintf(jpath, sizeof(jpath), "%s/jrn_%s.dat", core->journals_dir, info.game_id);
            journal_engine_open(&core->engine, jpath);
            core->mem_seq = core->engine.disk_tail_seq;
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
                rollback_detected = 1;
            }
        }
    }

    HostWallTime wall;
    clock_provider_get_wall_time(&wall);

    VirtualEmuTime emu;
    clock_provider_get_emu_time(&emu);

    ClockFilterOutput sample;
    int filter_res = clock_filter_process_tick(&core->filter, &wall, &emu, rollback_detected, &sample);
    if (filter_res == GDIARY_OK) {
        core->slice_accumulated_credited_s += sample.credited_duration_s;
        core->slice_accumulated_discarded_s += sample.discarded_duration_s;
        core->slice_accumulated_indet_s += sample.indeterminate_duration_s;
    }

    core->ticks_since_last_flush++;

    /* Flush condition: 30s elapsed or rollback detected */
    if (core->slice_accumulated_credited_s >= TRACKER_SLICE_INTERVAL_SECONDS ||
        core->ticks_since_last_flush >= TRACKER_SLICE_INTERVAL_SECONDS ||
        sample.current_state == CLOCK_STATE_ROLLBACK_DETECTED) {
        return tracker_core_flush(core);
    }

    return GDIARY_OK;
}

int tracker_core_shutdown(TrackerCore *core) {
    if (!core || !core->is_initialized) return GDIARY_ERR_NOT_INITIALIZED;

    if (core->is_game_active && core->slice_accumulated_credited_s > 0) {
        tracker_core_flush(core);
    }

    if (core->is_game_active && core->engine.is_open) {
        journal_engine_close(&core->engine);
    }

    /* Trigger consolidation on shutdown */
    ConsolidatorContext cctx;
    if (journal_consolidator_init(&cctx, core->db_dir, core->journals_dir) == GDIARY_OK) {
        journal_consolidator_run(&cctx);
    }

    core->is_initialized = 0;
    core->is_game_active = 0;
    return GDIARY_OK;
}
