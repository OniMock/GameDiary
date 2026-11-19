/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — 11-State Formal Clock Filter Implementation
 * -------------------------------------------------------------
 */

#include "clock_filter.h"
#include <string.h>

void clock_filter_init(ClockFilterContext *ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(ClockFilterContext));
    ctx->state = CLOCK_STATE_BOOT_STABILIZING;
    ctx->consecutive_samples = 0;
    ctx->is_initialized = 0;
    ctx->session_accumulated_credited_s = 0;
}

int clock_filter_process_tick(ClockFilterContext *ctx,
                              const HostWallTime *cur_wall,
                              const VirtualEmuTime *cur_emu,
                              int rollback_signaled,
                              ClockFilterOutput *out) {
    if (!ctx || !cur_wall || !cur_emu || !out) {
        return GDIARY_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(ClockFilterOutput));
    out->emu_time_us = cur_emu->emu_time_us;

    /* If wall clock is valid, copy it */
    if (cur_wall->is_valid) {
        out->recorded_wall_time = *cur_wall;
        out->wall_status = 0x00;
    } else {
        memset(&out->recorded_wall_time, 0, sizeof(HostWallTime));
        out->wall_status = JRNL_FLAG_WALL_UNAVAIL;
    }

    /* 1. Explicit Rollback Signaled from Journal Sequence (Scenario A) */
    if (rollback_signaled) {
        ctx->state = CLOCK_STATE_ROLLBACK_DETECTED;
        ctx->consecutive_samples = 0;
        out->current_state = CLOCK_STATE_ROLLBACK_DETECTED;
        out->credited_duration_s = 0;
        out->discarded_duration_s = 1;
        out->flags = JRNL_FLAG_ROLLBACK_RECONCILED;

        ctx->last_emu_time_us = cur_emu->emu_time_us;
        if (cur_wall->is_valid) {
            ctx->last_host_epoch = cur_wall->epoch_sec;
            ctx->last_wall_time = *cur_wall;
        }
        return GDIARY_OK;
    }

    /* 2. Boot Initialization & Stabilization Phase (first 5 samples) */
    if (!ctx->is_initialized || ctx->state == CLOCK_STATE_BOOT_STABILIZING) {
        ctx->state = CLOCK_STATE_BOOT_STABILIZING;
        ctx->consecutive_samples++;
        out->current_state = CLOCK_STATE_BOOT_STABILIZING;
        out->credited_duration_s = 0;
        out->discarded_duration_s = (ctx->is_initialized && cur_wall->is_valid &&
                                     cur_wall->epoch_sec >= ctx->last_host_epoch) ?
                                     (u32)(cur_wall->epoch_sec - ctx->last_host_epoch) : 1;
        out->flags = 0x00;

        ctx->last_emu_time_us = cur_emu->emu_time_us;
        if (cur_wall->is_valid) {
            ctx->last_host_epoch = cur_wall->epoch_sec;
            ctx->last_wall_time = *cur_wall;
        }
        if (ctx->consecutive_samples >= 5) {
            ctx->is_initialized = 1;
            ctx->consecutive_samples = 0;
            ctx->state = CLOCK_STATE_ACTIVE_NOMINAL;
        }
        return GDIARY_OK;
    }

    /* 3. Clock Failure: sceIoGetstat returned error / wall time unavailable */
    if (!cur_wall->is_valid) {
        ctx->state = CLOCK_STATE_CLOCK_FAILURE;
        out->current_state = CLOCK_STATE_CLOCK_FAILURE;
        out->wall_status = JRNL_FLAG_WALL_UNAVAIL;
        out->flags = JRNL_FLAG_WALL_UNAVAIL;

        u64 delta_emu_us = (cur_emu->emu_time_us >= ctx->last_emu_time_us) ?
                           (cur_emu->emu_time_us - ctx->last_emu_time_us) : 0;

        /* Clamped conservatively to max 1.0s to prevent turbo inflation */
        if (delta_emu_us >= 800000ULL) {
            out->credited_duration_s = 1;
        } else {
            out->credited_duration_s = 0;
        }

        ctx->session_accumulated_credited_s += out->credited_duration_s;
        ctx->last_emu_time_us = cur_emu->emu_time_us;
        return GDIARY_OK;
    }

    /* 4. Normal timing evaluation */
    s64 delta_host_signed = (s64)cur_wall->epoch_sec - (s64)ctx->last_host_epoch;

    /* Check for Discontinuity (NTP regression or macro jump > 30s) */
    if (delta_host_signed > 30 || delta_host_signed < 0) {
        ctx->state = CLOCK_STATE_WALL_CLOCK_DISCONTINUITY;
        ctx->consecutive_samples = 0;
        out->current_state = CLOCK_STATE_WALL_CLOCK_DISCONTINUITY;
        out->credited_duration_s = 0;
        out->discarded_duration_s = (delta_host_signed > 0) ? (u32)delta_host_signed : 0;
        out->flags = JRNL_FLAG_DISCONTINUITY;

        ctx->last_emu_time_us = cur_emu->emu_time_us;
        ctx->last_host_epoch = cur_wall->epoch_sec;
        ctx->last_wall_time = *cur_wall;
        return GDIARY_OK;
    }

    u32 delta_host_s = (u32)delta_host_signed;
    if (delta_host_s == 0) delta_host_s = 1; /* Clamp to minimal second slice */

    /* Check if CoreTiming regressed (Soft-reset of game engine without Save State rollback) */
    u64 delta_emu_us = 0;
    if (cur_emu->emu_time_us < ctx->last_emu_time_us) {
        /* Soft reset detected: reanchor baseline, zero delta for this tick */
        delta_emu_us = 0;
        ctx->last_emu_time_us = cur_emu->emu_time_us;
    } else {
        delta_emu_us = cur_emu->emu_time_us - ctx->last_emu_time_us;
    }

    double delta_sim_s = (double)delta_emu_us / 1000000.0;
    double ratio = delta_sim_s / (double)delta_host_s;

    /* 5. State Decision Logic */

    /* A. Paused: CPU virtual stalled in microseconds (threshold: delta_emu_us < 1000us) */
    if (delta_host_s >= 1 && delta_emu_us < 1000ULL) {
        if (ctx->state != CLOCK_STATE_EMU_PAUSED) {
            ctx->consecutive_samples++;
            if (ctx->consecutive_samples >= 2) {
                ctx->state = CLOCK_STATE_EMU_PAUSED;
                out->current_state = CLOCK_STATE_EMU_PAUSED;
                out->credited_duration_s = 0;
                out->discarded_duration_s = delta_host_s;
                out->flags = 0x00;
            } else {
                /* 1 sample of pause may be scheduler jitter, treat nominally with clamp */
                out->current_state = CLOCK_STATE_ACTIVE_NOMINAL;
                out->credited_duration_s = 0;
                out->discarded_duration_s = delta_host_s;
                out->flags = JRNL_FLAG_NOMINAL;
            }
        } else {
            out->current_state = CLOCK_STATE_EMU_PAUSED;
            out->credited_duration_s = 0;
            out->discarded_duration_s = delta_host_s;
            out->flags = 0x00;
        }
    }
    /* B. Fast-Forward (Turbo): Ratio >= 1.5 sustained for >= 3 samples */
    else if (ratio >= 1.5) {
        if (ctx->state != CLOCK_STATE_FAST_FORWARD) {
            ctx->consecutive_samples++;
            if (ctx->consecutive_samples >= 3) {
                ctx->state = CLOCK_STATE_FAST_FORWARD;
                out->current_state = CLOCK_STATE_FAST_FORWARD;
                out->credited_duration_s = delta_host_s; /* Clamped strictly to civil time */
                out->turbo_excess_s = (u32)(delta_sim_s > (double)delta_host_s ? (delta_sim_s - delta_host_s) : 0);
                out->flags = JRNL_FLAG_TURBO_CLAMP;
            } else {
                out->current_state = CLOCK_STATE_ACTIVE_NOMINAL;
                out->credited_duration_s = delta_host_s;
                out->flags = JRNL_FLAG_NOMINAL;
            }
        } else {
            out->current_state = CLOCK_STATE_FAST_FORWARD;
            out->credited_duration_s = delta_host_s;
            out->turbo_excess_s = (u32)(delta_sim_s > (double)delta_host_s ? (delta_sim_s - delta_host_s) : 0);
            out->flags = JRNL_FLAG_TURBO_CLAMP;
        }
    }
    /* C. Slow-Motion: 0.5 <= ratio < 0.85 sustained for >= 3 samples */
    else if (ratio >= 0.5 && ratio < 0.85) {
        if (ctx->state != CLOCK_STATE_SLOW_MOTION) {
            ctx->consecutive_samples++;
            if (ctx->consecutive_samples >= 3) {
                ctx->state = CLOCK_STATE_SLOW_MOTION;
                out->current_state = CLOCK_STATE_SLOW_MOTION;
                u32 sim_s = (u32)delta_sim_s;
                out->credited_duration_s = sim_s;
                out->lag_overhead_s = (delta_host_s > sim_s) ? (delta_host_s - sim_s) : 0;
                out->flags = JRNL_FLAG_NOMINAL;
            } else {
                out->current_state = CLOCK_STATE_ACTIVE_NOMINAL;
                out->credited_duration_s = delta_host_s;
                out->flags = JRNL_FLAG_NOMINAL;
            }
        } else {
            out->current_state = CLOCK_STATE_SLOW_MOTION;
            u32 sim_s = (u32)delta_sim_s;
            out->credited_duration_s = sim_s;
            out->lag_overhead_s = (delta_host_s > sim_s) ? (delta_host_s - sim_s) : 0;
            out->flags = JRNL_FLAG_NOMINAL;
        }
    }
    /* D. Severe Performance Degradation: 0 < ratio < 0.5 sustained for >= 3 samples */
    else if (ratio > 0.0 && ratio < 0.5) {
        if (ctx->state != CLOCK_STATE_EMU_PERF_DEGRADATION) {
            ctx->consecutive_samples++;
            if (ctx->consecutive_samples >= 3) {
                ctx->state = CLOCK_STATE_EMU_PERF_DEGRADATION;
                out->current_state = CLOCK_STATE_EMU_PERF_DEGRADATION;
                u32 sim_s = (u32)delta_sim_s;
                out->credited_duration_s = sim_s;
                out->lag_overhead_s = (delta_host_s > sim_s) ? (delta_host_s - sim_s) : 0;
                out->flags = JRNL_FLAG_NOMINAL;
            } else {
                out->current_state = CLOCK_STATE_ACTIVE_NOMINAL;
                out->credited_duration_s = (u32)delta_sim_s;
                out->flags = JRNL_FLAG_NOMINAL;
            }
        } else {
            out->current_state = CLOCK_STATE_EMU_PERF_DEGRADATION;
            u32 sim_s = (u32)delta_sim_s;
            out->credited_duration_s = sim_s;
            out->lag_overhead_s = (delta_host_s > sim_s) ? (delta_host_s - sim_s) : 0;
            out->flags = JRNL_FLAG_NOMINAL;
        }
    }
    /* E. Thread Starvation: Host delayed > 2.0s but clocks ran in sync (0.85 <= ratio <= 1.15) */
    else if (delta_host_s > 2 && ratio >= 0.85 && ratio <= 1.15) {
        ctx->state = CLOCK_STATE_THREAD_STARVATION;
        out->current_state = CLOCK_STATE_THREAD_STARVATION;
        out->credited_duration_s = (u32)delta_sim_s;
        out->flags = JRNL_FLAG_NOMINAL;
        ctx->consecutive_samples = 1;
    }
    /* F. Active Nominal: Balanced 0.85 <= ratio <= 1.15 */
    else if (ratio >= 0.85 && ratio <= 1.15) {
        ctx->state = CLOCK_STATE_ACTIVE_NOMINAL;
        ctx->consecutive_samples = 0;
        out->current_state = CLOCK_STATE_ACTIVE_NOMINAL;
        out->credited_duration_s = delta_host_s;
        out->flags = JRNL_FLAG_NOMINAL;
    }
    /* G. Ambiguous Drift: Unclassified or conflicting drift */
    else {
        ctx->state = CLOCK_STATE_AMBIGUOUS_DRIFT;
        ctx->consecutive_samples = 0;
        out->current_state = CLOCK_STATE_AMBIGUOUS_DRIFT;
        out->credited_duration_s = 0;
        out->indeterminate_duration_s = delta_host_s;
        out->flags = JRNL_FLAG_TIME_AMBIGUOUS;
    }

    ctx->session_accumulated_credited_s += out->credited_duration_s;
    ctx->last_emu_time_us = cur_emu->emu_time_us;
    ctx->last_host_epoch = cur_wall->epoch_sec;
    ctx->last_wall_time = *cur_wall;

    return GDIARY_OK;
}
