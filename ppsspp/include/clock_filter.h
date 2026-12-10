#ifndef _CLOCK_FILTER_H_
#define _CLOCK_FILTER_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Formal Clock Filter (Model C)
 *
 *  9 actively emitted states + 5 reserved/deprecated enum IDs
 *  preserved for binary/enum compatibility.
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "clock_provider.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Explicit speed-eligibility floor (4%) and pause protection ceiling (6s) */
#define CLOCK_FILTER_MIN_ELIGIBLE_RATIO  0.04
#define CLOCK_FILTER_MAX_PAUSE_HOST_US   6000000LL
#define CLOCK_FILTER_MIN_PROBE_EMU_US    10000ULL
#define CLOCK_FILTER_MAX_PROBE_WALL_MS   1500U

typedef enum {
    CLOCK_STATE_BOOT_STABILIZING = 1,
    CLOCK_STATE_ACTIVE_NOMINAL,
    CLOCK_STATE_EMU_PAUSED,
    CLOCK_STATE_FAST_FORWARD,
    CLOCK_STATE_SLOW_MOTION,             /* RESERVED / DEPRECATED: not emitted by current implementation */
    CLOCK_STATE_EMU_PERF_DEGRADATION,    /* RESERVED / DEPRECATED: not emitted by current implementation */
    CLOCK_STATE_THREAD_STARVATION,       /* RESERVED / DEPRECATED: not emitted by current implementation */
    CLOCK_STATE_WALL_CLOCK_DISCONTINUITY,
    CLOCK_STATE_ROLLBACK_DETECTED,
    CLOCK_STATE_CLOCK_FAILURE,           /* RESERVED / DEPRECATED: not emitted by current implementation */
    CLOCK_STATE_AMBIGUOUS_DRIFT,         /* RESERVED / DEPRECATED: not emitted by current implementation */
    CLOCK_STATE_TRANSIENT_STALL,
    CLOCK_STATE_HOST_SUSPENDED,
    CLOCK_STATE_CLOCK_SOURCE_ERROR
} ClockFilterState;

typedef struct {
    ClockFilterState current_state;
    u32 credited_duration_s;
    u32 discarded_duration_s;
    u32 indeterminate_duration_s;
    u32 turbo_excess_s;
    u32 lag_overhead_s;
    u32 flags;
    u8  wall_status;
    HostWallTime recorded_wall_time;
    u64 emu_time_us;
} ClockFilterOutput;

typedef struct {
    ClockFilterState state;
    u32 consecutive_samples;
    u64 last_host_epoch;
    u64 last_host_us;
    u64 last_emu_time_us;
    u64 credit_remainder_us;
    u64 pending_stall_us;
    u64 pending_stall_emu_us;
    double pending_stall_ratio;
    u64 trusted_active_elapsed_us;
    u32 recovery_samples;
    u32 consecutive_regressions;
    double ema_speed_ratio;
    HostWallTime last_wall_time;
    int is_initialized;
    u32 session_accumulated_credited_s;
} ClockFilterContext;

void clock_filter_init(ClockFilterContext *ctx);

int  clock_filter_process_tick(ClockFilterContext *ctx,
                              const HostWallTime *cur_wall,
                              const VirtualEmuTime *cur_emu,
                              int rollback_signaled,
                              ClockFilterOutput *out);

u32  clock_filter_get_probe_interval_us(const ClockFilterContext *ctx, u64 emu_since_flip_us);

int  clock_filter_should_probe(const ClockFilterContext *ctx,
                               u64 emu_since_probe_us,
                               u64 emu_since_flip_us,
                               u32 wall_elapsed_ms);

#ifdef __cplusplus
}
#endif

#endif /* _CLOCK_FILTER_H_ */
