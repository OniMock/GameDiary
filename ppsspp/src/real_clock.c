/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Monotonic Real-Time UI Clock (B7)
 *
 *  Hybrid estimator:
 *   - Primary sub-probe progress: d_emu_us / speed_ratio
 *   - Calibration source: HostWallTime (sceIoGetstat mtime)
 *     probed on-demand at low frequency (never per 10ms tick)
 *   - Safe fallback: continues monotonically on CLOCK_SOURCE_ERROR
 *   - 1s-resolution FS safe: keeps anchor across zero-delta
 *     mtime samples and avoids premature sub-second jumps
 * -------------------------------------------------------------
 */

#include "real_clock.h"
#include "clock_provider.h"
#include <string.h>

#define REAL_CLOCK_MIN_SPEED          0.05
#define REAL_CLOCK_MAX_SPEED          10.0
#define REAL_CLOCK_URGENT_EMU_MIN_US  200000ULL   /* 200ms virtual minimum between urgent probes */
#define REAL_CLOCK_URGENT_REAL_MIN_US 250000ULL   /* 250ms est real minimum between urgent probes */
#define REAL_CLOCK_IDLE_EMU_MIN_US    1000000ULL  /* 1s virtual minimum between idle probes */
#define REAL_CLOCK_IDLE_REAL_MIN_US   4000000ULL  /* 4s est real minimum between idle probes */
#define REAL_CLOCK_IO_RETRY_EMU_US    500000ULL   /* 500ms virtual minimum between probe attempts */
#define REAL_CLOCK_SUSPEND_JUMP_US    10000000ULL /* >=10s wall jump treated as host suspend */

static double clamp_speed(double s) {
    if (s < REAL_CLOCK_MIN_SPEED) return REAL_CLOCK_MIN_SPEED;
    if (s > REAL_CLOCK_MAX_SPEED) return REAL_CLOCK_MAX_SPEED;
    return s;
}

static u64 wall_to_us(const HostWallTime *w) {
    return w->epoch_sec * 1000000ULL +
           (u64)((w->microsecond < 1000000U) ? w->microsecond : 0U);
}

static void calibrate_from_probe(RealClockContext *ctx, u64 cur_emu_us) {
    HostWallTime wall;
    memset(&wall, 0, sizeof(wall));
    ctx->last_io_attempt_emu_us = cur_emu_us;
    ctx->probe_count++;

    if (clock_provider_probe_wall_time(&wall) != GDIARY_OK || !wall.is_valid) {
        ctx->wall_valid = 0;
        ctx->emu_since_probe_us = 0;
        ctx->est_real_since_probe_us = 0;
        return;
    }

    if (wall.microsecond != 0) {
        ctx->subsecond_capable = 1;
    }

    u64 cur_host_us = wall_to_us(&wall);
    ctx->diag_last_probe_wall_us = cur_host_us;

    if (!ctx->wall_valid) {
        /* First valid wall anchor (or recovery from CLOCK_SOURCE_ERROR) */
        ctx->wall_valid = 1;
        ctx->anchor_host_us = cur_host_us;
        ctx->anchor_real_us = ctx->now_real_us;
        ctx->last_probe_host_us = cur_host_us;
        ctx->last_seen_host_us = cur_host_us;
        ctx->real_at_anchor_us = ctx->now_real_us;
        ctx->last_probe_emu_us = cur_emu_us;
        ctx->emu_since_probe_us = 0;
        ctx->est_real_since_probe_us = 0;
        return;
    }

    /* Handle host wall-clock regression safely: reanchor without regressing now_real_us */
    if (cur_host_us < ctx->last_probe_host_us || cur_host_us < ctx->anchor_host_us) {
        ctx->anchor_host_us = cur_host_us;
        ctx->anchor_real_us = ctx->now_real_us;
        ctx->last_probe_host_us = cur_host_us;
        ctx->last_seen_host_us = cur_host_us;
        ctx->real_at_anchor_us = ctx->now_real_us;
        ctx->last_probe_emu_us = cur_emu_us;
        ctx->emu_since_probe_us = 0;
        ctx->est_real_since_probe_us = 0;
        return;
    }

    ctx->last_seen_host_us = cur_host_us;
    u64 d_host_us = cur_host_us - ctx->last_probe_host_us;
    u64 d_emu_us = (cur_emu_us >= ctx->last_probe_emu_us)
                   ? (cur_emu_us - ctx->last_probe_emu_us)
                   : 0ULL;

    /* Ignore large host suspend jumps */
    if (d_host_us >= REAL_CLOCK_SUSPEND_JUMP_US) {
        ctx->anchor_host_us = cur_host_us;
        ctx->anchor_real_us = ctx->now_real_us;
        ctx->last_probe_host_us = cur_host_us;
        ctx->real_at_anchor_us = ctx->now_real_us;
        ctx->last_probe_emu_us = cur_emu_us;
        ctx->emu_since_probe_us = 0;
        ctx->est_real_since_probe_us = 0;
        return;
    }

    if (d_host_us == 0) {
        /*
         * 1-second resolution filesystem (e.g., Linux/Android SAF):
         * mtime has not ticked yet. Keep last_probe_host_us/last_probe_emu_us anchored!
         * If >= 1s virtual elapsed without mtime changing, emu is running faster than 1x.
         */
        if (d_emu_us >= 1000000ULL) {
            double lower_bound_speed = clamp_speed((double)d_emu_us / 1000000.0);
            if (lower_bound_speed > ctx->speed_ratio) {
                ctx->speed_ratio = lower_bound_speed;
            }
        }
        ctx->emu_since_probe_us = 0;
        ctx->est_real_since_probe_us = 0;
        return;
    }

    if (ctx->subsecond_capable) {
        /* High-resolution wall clock (e.g., Windows NTFS) */
        if (d_emu_us > 0) {
            double measured = clamp_speed((double)d_emu_us / (double)d_host_us);
            /* Fast adaptation so sudden Slow-Mo/Turbo changes converge quickly */
            ctx->speed_ratio = clamp_speed(0.85 * measured + 0.15 * ctx->speed_ratio);
        }
        /* Monotonic catch-up if real wall time exceeded virtual estimate (e.g., entering Slow-Mo) */
        if (d_host_us > ctx->est_real_since_probe_us) {
            ctx->now_real_us += (d_host_us - ctx->est_real_since_probe_us);
        }
        ctx->last_probe_host_us = cur_host_us;
        ctx->last_probe_emu_us = cur_emu_us;
        ctx->emu_since_probe_us = 0;
        ctx->est_real_since_probe_us = 0;
    } else {
        /*
         * 1-second resolution filesystem:
         * Maintain long-term anchor (anchor_host_us, anchor_real_us) for conservative
         * lower-bound catch-up so 2s window resets never lose fractional seconds.
         * Update speed_ratio independently over >= 2s windows outside the 1x band.
         */
        u64 total_host_us = cur_host_us - ctx->anchor_host_us;
        if (total_host_us >= 1000000ULL) {
            u64 guaranteed_min_us = ctx->anchor_real_us + (total_host_us - 1000000ULL);
            if (ctx->now_real_us < guaranteed_min_us) {
                ctx->now_real_us = guaranteed_min_us;
            }
        }
        if (d_host_us >= 2000000ULL) {
            u64 min_1x_us = d_host_us - 1000000ULL;
            u64 max_1x_us = d_host_us + 1000000ULL;
            if (d_emu_us > 0 && (d_host_us >= 4000000ULL || d_emu_us < min_1x_us || d_emu_us > max_1x_us)) {
                double measured = clamp_speed((double)d_emu_us / (double)d_host_us);
                double alpha = (d_emu_us < min_1x_us) ? 0.95 : 0.85;
                ctx->speed_ratio = clamp_speed(alpha * measured + (1.0 - alpha) * ctx->speed_ratio);
            }
            ctx->last_probe_host_us = cur_host_us;
            ctx->real_at_anchor_us = ctx->now_real_us;
            ctx->last_probe_emu_us = cur_emu_us;
        }
        ctx->emu_since_probe_us = 0;
        ctx->est_real_since_probe_us = 0;
    }
}

void real_clock_init(RealClockContext *ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(RealClockContext));
    ctx->speed_ratio = 1.0;
}

u32 real_clock_update(RealClockContext *ctx, int urgent, int *out_emu_regressed) {
    if (out_emu_regressed) {
        *out_emu_regressed = 0;
    }
    if (!ctx) return 0U;

    VirtualEmuTime emu;
    memset(&emu, 0, sizeof(emu));
    if (clock_provider_get_emu_time(&emu) != GDIARY_OK) {
        return (u32)(ctx->now_real_us / 1000ULL);
    }

    if (!ctx->initialized) {
        ctx->initialized = 1;
        ctx->last_emu_us = emu.emu_time_us;
        ctx->last_probe_emu_us = emu.emu_time_us;
        ctx->last_io_attempt_emu_us = emu.emu_time_us;
        ctx->was_urgent = urgent ? 1 : 0;
        calibrate_from_probe(ctx, emu.emu_time_us);
        return (u32)(ctx->now_real_us / 1000ULL);
    }

    /* Detect virtual clock regression (e.g. Load State to an earlier save) */
    if (emu.emu_time_us < ctx->last_emu_us) {
        ctx->load_state_resets++;
        ctx->last_emu_us = emu.emu_time_us;
        ctx->last_probe_emu_us = emu.emu_time_us;
        ctx->last_io_attempt_emu_us = emu.emu_time_us;
        ctx->emu_since_probe_us = 0;
        ctx->est_real_since_probe_us = 0;
        if (out_emu_regressed) {
            *out_emu_regressed = 1;
        }
        /* Reanchor host probe without regressing now_real_us */
        ctx->wall_valid = 0;
        calibrate_from_probe(ctx, emu.emu_time_us);
        ctx->was_urgent = urgent ? 1 : 0;
        return (u32)(ctx->now_real_us / 1000ULL);
    }

    u64 d_emu_us = emu.emu_time_us - ctx->last_emu_us;
    ctx->last_emu_us = emu.emu_time_us;
    ctx->diag_last_raw_emu_us = emu.emu_time_us;
    ctx->diag_last_before_real_us = ctx->now_real_us;

    double speed = clamp_speed(ctx->speed_ratio);
    u64 d_real_us = (u64)((double)d_emu_us / speed);
    ctx->now_real_us += d_real_us;
    if (!ctx->subsecond_capable && ctx->wall_valid && ctx->last_seen_host_us >= ctx->anchor_host_us) {
        /* On 1s-resolution FS, cap at exact quantization upper bound (D + 1s) from long-term anchor */
        u64 host_elapsed_floor_us = ctx->last_seen_host_us - ctx->anchor_host_us;
        u64 ceiling_us = ctx->anchor_real_us + host_elapsed_floor_us + 1000000ULL;
        ctx->diag_last_ceiling_us = ceiling_us;
        if (ctx->now_real_us > ceiling_us) {
            ctx->now_real_us = ceiling_us;
        }
    } else {
        ctx->diag_last_ceiling_us = 0ULL;
    }
    ctx->emu_since_probe_us += d_emu_us;
    ctx->est_real_since_probe_us += d_real_us;

    u64 emu_since_attempt = (emu.emu_time_us >= ctx->last_io_attempt_emu_us)
                            ? (emu.emu_time_us - ctx->last_io_attempt_emu_us)
                            : REAL_CLOCK_IO_RETRY_EMU_US;

    int should_probe = 0;
    if (urgent && !ctx->was_urgent) {
        /* Entered urgent state (hotkey hold or OSD fallback): anchor if not recently probed */
        if (emu_since_attempt >= REAL_CLOCK_URGENT_EMU_MIN_US ||
            ctx->est_real_since_probe_us >= REAL_CLOCK_URGENT_REAL_MIN_US) {
            should_probe = 1;
        }
    } else if (urgent) {
        if (ctx->emu_since_probe_us >= REAL_CLOCK_URGENT_EMU_MIN_US &&
            ctx->est_real_since_probe_us >= REAL_CLOCK_URGENT_REAL_MIN_US &&
            emu_since_attempt >= REAL_CLOCK_URGENT_EMU_MIN_US) {
            should_probe = 1;
        } else if (!ctx->subsecond_capable && emu_since_attempt >= REAL_CLOCK_IO_RETRY_EMU_US &&
                   ctx->est_real_since_probe_us >= REAL_CLOCK_URGENT_REAL_MIN_US) {
            should_probe = 1;
        }
    } else {
        if (ctx->emu_since_probe_us >= REAL_CLOCK_IDLE_EMU_MIN_US &&
            ctx->est_real_since_probe_us >= REAL_CLOCK_IDLE_REAL_MIN_US &&
            emu_since_attempt >= REAL_CLOCK_IO_RETRY_EMU_US) {
            should_probe = 1;
        }
    }

    if (should_probe) {
        calibrate_from_probe(ctx, emu.emu_time_us);
    }

    ctx->was_urgent = urgent ? 1 : 0;
    ctx->diag_last_after_real_us = ctx->now_real_us;
    return (u32)(ctx->now_real_us / 1000ULL);
}
