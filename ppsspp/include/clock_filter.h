#ifndef _CLOCK_FILTER_H_
#define _CLOCK_FILTER_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — 11-State Formal Clock Filter
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "clock_provider.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CLOCK_STATE_BOOT_STABILIZING = 1,
    CLOCK_STATE_ACTIVE_NOMINAL,
    CLOCK_STATE_EMU_PAUSED,
    CLOCK_STATE_FAST_FORWARD,
    CLOCK_STATE_SLOW_MOTION,
    CLOCK_STATE_EMU_PERF_DEGRADATION,
    CLOCK_STATE_THREAD_STARVATION,
    CLOCK_STATE_WALL_CLOCK_DISCONTINUITY,
    CLOCK_STATE_ROLLBACK_DETECTED,
    CLOCK_STATE_CLOCK_FAILURE,
    CLOCK_STATE_AMBIGUOUS_DRIFT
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
    u64 last_emu_time_us;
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

#ifdef __cplusplus
}
#endif

#endif /* _CLOCK_FILTER_H_ */
