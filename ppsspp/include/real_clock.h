#ifndef _PPSSPP_REAL_CLOCK_H_
#define _PPSSPP_REAL_CLOCK_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Monotonic Real-Time UI Clock (B7)
 *
 *  Provides a monotonic u32 millisecond clock (now_real_ms)
 *  decoupled from virtual MIPS speed for UI consumers:
 *   - Hotkey hold duration (input_combo_poll)
 *   - Fallback OSD lifetime (osd_notification_is_active/render)
 *
 *  Strictly separated from TrackerCore playtime accounting.
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    u64    now_real_us;
    u64    last_emu_us;
    u64    anchor_host_us;
    u64    anchor_real_us;
    u64    last_probe_emu_us;
    u64    last_probe_host_us;
    u64    last_seen_host_us;
    u64    real_at_anchor_us;
    u64    last_io_attempt_emu_us;
    u64    emu_since_probe_us;
    u64    est_real_since_probe_us;
    double speed_ratio;
    int    initialized;
    int    wall_valid;
    int    subsecond_capable;
    int    was_urgent;
    u32    probe_count;
    u32    load_state_resets;
    /* Passive diagnostic telemetry fields (read-only consumers) */
    u64    diag_last_before_real_us;
    u64    diag_last_after_real_us;
    u64    diag_last_ceiling_us;
    u64    diag_last_probe_wall_us;
    u64    diag_last_raw_emu_us;
} RealClockContext;

void real_clock_init(RealClockContext *ctx);

/**
 * @brief Advances and returns the monotonic real-time UI clock in milliseconds.
 *
 * @param ctx               Pointer to RealClockContext.
 * @param urgent            Non-zero when hotkey is held or fallback OSD is active.
 * @param out_emu_regressed Optional output set to 1 if virtual emu clock regressed (Load State).
 * @return Monotonic real-time milliseconds (u32).
 */
u32 real_clock_update(RealClockContext *ctx, int urgent, int *out_emu_regressed);

#ifdef __cplusplus
}
#endif

#endif /* _PPSSPP_REAL_CLOCK_H_ */
