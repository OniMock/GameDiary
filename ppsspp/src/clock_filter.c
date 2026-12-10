/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Model C Formal Clock Filter Implementation
 *
 *  Active civil time gated by MIPS activity, with:
 *   - Zero silent fallback to simulated time (CLOCK_STATE_CLOCK_SOURCE_ERROR)
 *   - Sub-second telescoping preservation (credit_remainder_us)
 *   - Asymmetric EMA speed tracking for adaptive probe intervals
 *   - Explicit separation of active elapsed time (trusted_active_elapsed_us)
 * -------------------------------------------------------------
 */

#include "clock_filter.h"
#include <string.h>

void clock_filter_init(ClockFilterContext *ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(ClockFilterContext));
    ctx->state = CLOCK_STATE_BOOT_STABILIZING;
    ctx->ema_speed_ratio = 1.0;
}

static double clamp_double(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void clear_pending_stall(ClockFilterContext *ctx) {
    ctx->pending_stall_us = 0;
    ctx->pending_stall_emu_us = 0;
    ctx->pending_stall_ratio = 0.0;
}

static void reanchor_baselines(ClockFilterContext *ctx, const HostWallTime *cur_wall,
                               u64 cur_host_us, u64 cur_emu_us) {
    ctx->last_host_us = cur_host_us;
    ctx->last_host_epoch = cur_host_us / 1000000ULL;
    ctx->last_emu_time_us = cur_emu_us;
    if (cur_wall && cur_wall->is_valid) {
        ctx->last_wall_time = *cur_wall;
    }
}

u32 clock_filter_get_probe_interval_us(const ClockFilterContext *ctx, u64 emu_since_flip_us) {
    double ema = (ctx && ctx->ema_speed_ratio > 0.0) ? ctx->ema_speed_ratio : 1.0;
    double target_ms = clamp_double(250.0 * ema, 10.0, 1000.0);

    /* Preventive Turbo cap: if >= 1s virtual elapsed without host second flip, cap at 1000ms */
    if (emu_since_flip_us >= 1000000ULL && target_ms < 1000.0) {
        target_ms = 1000.0;
    }

    /* Quantize up to 10ms worker sleep granularity */
    u32 steps_10ms = (u32)((target_ms + 9.999) / 10.0);
    if (steps_10ms < 1U) steps_10ms = 1U;
    if (steps_10ms > 100U) steps_10ms = 100U;
    return steps_10ms * 10000U;
}

int clock_filter_should_probe(const ClockFilterContext *ctx,
                              u64 emu_since_probe_us,
                              u64 emu_since_flip_us,
                              u32 wall_elapsed_ms) {
    u32 probe_interval_us = clock_filter_get_probe_interval_us(ctx, emu_since_flip_us);
    if (emu_since_probe_us >= (u64)probe_interval_us) {
        return 1;
    }
    if (emu_since_probe_us >= CLOCK_FILTER_MIN_PROBE_EMU_US &&
        wall_elapsed_ms >= CLOCK_FILTER_MAX_PROBE_WALL_MS) {
        return 1;
    }
    return 0;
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

    /* 1. Clock Source Unavailable / Invalid -> CLOCK_SOURCE_ERROR (0s credit, NO MIPS fallback) */
    if (!cur_wall->is_valid) {
        ctx->state = CLOCK_STATE_CLOCK_SOURCE_ERROR;
        ctx->recovery_samples = 0;
        ctx->consecutive_regressions = 0;
        clear_pending_stall(ctx);
        out->current_state = CLOCK_STATE_CLOCK_SOURCE_ERROR;
        out->wall_status = JRNL_FLAG_WALL_UNAVAIL;
        out->flags = JRNL_FLAG_WALL_UNAVAIL;
        out->credited_duration_s = 0;
        return GDIARY_OK;
    }

    out->recorded_wall_time = *cur_wall;
    out->wall_status = 0x00;

    u64 cur_host_us = cur_wall->epoch_sec * 1000000ULL +
                      (u64)((cur_wall->microsecond < 1000000U) ? cur_wall->microsecond : 0U);
    u64 cur_emu_us = cur_emu->emu_time_us;

    /* 2. Boot Initialization or Recovery from CLOCK_SOURCE_ERROR (requires 2 valid samples) */
    if (!ctx->is_initialized || ctx->state == CLOCK_STATE_CLOCK_SOURCE_ERROR) {
        reanchor_baselines(ctx, cur_wall, cur_host_us, cur_emu_us);
        clear_pending_stall(ctx);
        ctx->recovery_samples++;
        out->current_state = (ctx->state == CLOCK_STATE_CLOCK_SOURCE_ERROR)
                             ? CLOCK_STATE_CLOCK_SOURCE_ERROR
                             : CLOCK_STATE_BOOT_STABILIZING;
        out->credited_duration_s = 0;
        out->discarded_duration_s = 1;
        out->flags = 0x00;

        if (ctx->recovery_samples >= 2) {
            ctx->is_initialized = 1;
            ctx->consecutive_regressions = 0;
            ctx->state = CLOCK_STATE_ACTIVE_NOMINAL;
        }
        return GDIARY_OK;
    }

    /* 3. Save State Rollback or Soft-Reset (NEVER confuse with EMU_PAUSED) */
    if (rollback_signaled || cur_emu_us < ctx->last_emu_time_us) {
        reanchor_baselines(ctx, cur_wall, cur_host_us, cur_emu_us);
        clear_pending_stall(ctx);
        ctx->state = CLOCK_STATE_ACTIVE_NOMINAL;
        out->current_state = rollback_signaled ? CLOCK_STATE_ROLLBACK_DETECTED : CLOCK_STATE_ACTIVE_NOMINAL;
        out->credited_duration_s = 0;
        out->discarded_duration_s = 1;
        out->flags = rollback_signaled ? JRNL_FLAG_ROLLBACK_RECONCILED : JRNL_FLAG_NOMINAL;
        return GDIARY_OK;
    }

    s64 d_host_us = (s64)cur_host_us - (s64)ctx->last_host_us;
    u64 d_emu_us  = cur_emu_us - ctx->last_emu_time_us;

    /* 4. Wall-Clock Discontinuity (< 0 or >= 3600s) */
    if (d_host_us < 0 || d_host_us >= 3600000000LL) {
        reanchor_baselines(ctx, cur_wall, cur_host_us, cur_emu_us);
        clear_pending_stall(ctx);
        out->discarded_duration_s = (d_host_us > 0) ? (u32)(d_host_us / 1000000LL) : 0U;

        if (d_host_us < 0) {
            ctx->consecutive_regressions++;
            if (ctx->consecutive_regressions >= 3) {
                ctx->state = CLOCK_STATE_CLOCK_SOURCE_ERROR;
                ctx->recovery_samples = 0;
                ctx->consecutive_regressions = 0;
                out->current_state = CLOCK_STATE_CLOCK_SOURCE_ERROR;
                out->flags = JRNL_FLAG_DISCONTINUITY;
                out->credited_duration_s = 0;
                return GDIARY_OK;
            }
        } else {
            ctx->consecutive_regressions = 0;
        }

        ctx->state = CLOCK_STATE_WALL_CLOCK_DISCONTINUITY;
        out->current_state = CLOCK_STATE_WALL_CLOCK_DISCONTINUITY;
        out->flags = JRNL_FLAG_DISCONTINUITY;
        out->credited_duration_s = 0;
        return GDIARY_OK;
    }

    /* 5. Same integer second on 1s/2s FS: keep anchors untouched */
    if (d_host_us == 0) {
        out->current_state = ctx->state;
        out->credited_duration_s = 0;
        out->flags = JRNL_FLAG_NOMINAL;
        return GDIARY_OK;
    }

    /* Positive host advance interrupts any regression sequence */
    ctx->consecutive_regressions = 0;

    double d_host_s = (double)d_host_us / 1000000.0;
    double d_emu_s  = (double)d_emu_us / 1000000.0;
    double ratio    = d_emu_s / d_host_s;
    double prev_ema = ctx->ema_speed_ratio;

    double alpha = (ratio < ctx->ema_speed_ratio) ? 0.6 : 0.3;
    ctx->ema_speed_ratio = (1.0 - alpha) * ctx->ema_speed_ratio +
                           alpha * clamp_double(ratio, CLOCK_FILTER_MIN_ELIGIBLE_RATIO, 10.0);

    /* 6. Paused (<= 30s) or Suspended (> 30s and < 3600s):
     *    Speeds below CLOCK_FILTER_MIN_ELIGIBLE_RATIO (4%, including 1%) are non-eligible. */
    if (d_emu_us < 1000ULL || d_host_us > CLOCK_FILTER_MAX_PAUSE_HOST_US ||
        ratio < CLOCK_FILTER_MIN_ELIGIBLE_RATIO) {
        reanchor_baselines(ctx, cur_wall, cur_host_us, cur_emu_us);
        clear_pending_stall(ctx);
        ctx->state = (d_host_us > 30000000LL) ? CLOCK_STATE_HOST_SUSPENDED : CLOCK_STATE_EMU_PAUSED;
        out->current_state = ctx->state;
        out->credited_duration_s = 0;
        out->discarded_duration_s = (u32)(d_host_us / 1000000LL);
        out->flags = 0x00;
        return GDIARY_OK;
    }

    /* 7. Ambiguity / Short-Pause Zone:
     *    - Low absolute speed (< 15%), OR
     *    - Abrupt drop from nominal/Turbo regime (prev_ema >= 0.75 && ratio < 0.45)
     *      which catches short pauses (~0.35s..1.4s) aggregated into a 250ms probe.
     */
    int abrupt_drop = (prev_ema >= 0.75 && ratio < 0.45);
    if (ratio < 0.15 || (abrupt_drop && ctx->state != CLOCK_STATE_TRANSIENT_STALL)) {
        reanchor_baselines(ctx, cur_wall, cur_host_us, cur_emu_us);
        if (ctx->state != CLOCK_STATE_TRANSIENT_STALL) {
            ctx->state = CLOCK_STATE_TRANSIENT_STALL;
            ctx->pending_stall_us = (u64)d_host_us;
            ctx->pending_stall_emu_us = d_emu_us;
            ctx->pending_stall_ratio = ratio;
            out->current_state = CLOCK_STATE_TRANSIENT_STALL;
            out->credited_duration_s = 0;
            out->flags = JRNL_FLAG_NOMINAL;
            return GDIARY_OK;
        }
        /* 2nd consecutive sample < 15%:
         * Confirm sustained slow-motion only if consistent with prior stall ratio;
         * otherwise credit conservatively via pending_stall_emu_us. */
        u64 prior_credit_us = (ratio <= ctx->pending_stall_ratio * 1.6)
                              ? ctx->pending_stall_us
                              : ((ctx->pending_stall_emu_us < ctx->pending_stall_us)
                                 ? ctx->pending_stall_emu_us
                                 : ctx->pending_stall_us);
        u64 accepted_us = prior_credit_us + (u64)d_host_us;
        u64 discarded_us = ctx->pending_stall_us - prior_credit_us;
        clear_pending_stall(ctx);
        ctx->state = CLOCK_STATE_ACTIVE_NOMINAL;
        ctx->trusted_active_elapsed_us += accepted_us;
        ctx->credit_remainder_us += accepted_us;
        u32 sec = (u32)(ctx->credit_remainder_us / 1000000ULL);
        ctx->credit_remainder_us %= 1000000ULL;

        ctx->session_accumulated_credited_s += sec;
        out->current_state = CLOCK_STATE_ACTIVE_NOMINAL;
        out->credited_duration_s = sec;
        out->discarded_duration_s = (u32)(discarded_us / 1000000ULL);
        out->flags = JRNL_FLAG_NOMINAL;
        return GDIARY_OK;
    }

    /* 8. Active (>= 15%): resolve any prior TRANSIENT_STALL conservatively */
    u64 accepted_us = (u64)d_host_us;
    u64 discarded_us = 0;
    if (ctx->state == CLOCK_STATE_TRANSIENT_STALL) {
        if (ratio >= 0.65 || ratio > ctx->pending_stall_ratio * 1.6) {
            /* Return to nominal/Turbo OR jump after pause: partial credit of active emu time only */
            u64 partial_us = (ctx->pending_stall_emu_us < ctx->pending_stall_us)
                             ? ctx->pending_stall_emu_us
                             : ctx->pending_stall_us;
            accepted_us += partial_us;
            discarded_us = ctx->pending_stall_us - partial_us;
            if (ratio >= 0.65) {
                /* Confirmed pause, not slow-motion: do not let pause sample poison EMA */
                ctx->ema_speed_ratio = clamp_double(ratio, CLOCK_FILTER_MIN_ELIGIBLE_RATIO, 10.0);
            }
        } else {
            /* Sustained slow-motion (e.g. 20% -> 20%): credit pending civil time */
            accepted_us += ctx->pending_stall_us;
        }
    }
    clear_pending_stall(ctx);
    reanchor_baselines(ctx, cur_wall, cur_host_us, cur_emu_us);
    ctx->state = CLOCK_STATE_ACTIVE_NOMINAL;

    ctx->trusted_active_elapsed_us += accepted_us;
    ctx->credit_remainder_us += accepted_us;
    u32 sec = (u32)(ctx->credit_remainder_us / 1000000ULL);
    ctx->credit_remainder_us %= 1000000ULL;

    ctx->session_accumulated_credited_s += sec;
    out->current_state = (ratio >= 1.5) ? CLOCK_STATE_FAST_FORWARD : CLOCK_STATE_ACTIVE_NOMINAL;
    out->credited_duration_s = sec;
    out->discarded_duration_s = (u32)(discarded_us / 1000000ULL);
    out->turbo_excess_s = (ratio >= 1.5 && d_emu_s > d_host_s) ? (u32)(d_emu_s - d_host_s) : 0U;
    out->flags = (ratio >= 1.5) ? JRNL_FLAG_TURBO_CLAMP : JRNL_FLAG_NOMINAL;
    return GDIARY_OK;
}
