#ifndef _TRACKER_CORE_H_
#define _TRACKER_CORE_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Production Tracker Core Engine
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "clock_filter.h"
#include "session_manager.h"
#include "journal_engine.h"
#include "persistence_manager.h"
#include "game_detector.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TRACKER_SLICE_INTERVAL_SECONDS 30U

typedef struct {
    char db_dir[160];
    char journals_dir[160];
    char current_disc_id[16];
    u32 current_game_uid;
    u64 mem_seq;
    u64 last_seen_emu;
    u64 session_accumulated_credited_s;
    u32 slice_accumulated_credited_s;
    u32 slice_accumulated_discarded_s;
    u32 slice_accumulated_indet_s;
    u32 ticks_since_last_flush;

    SceOff current_session_offset;
    u32 session_start_ts;
    u32 last_recorded_session_ts;
    u32 session_total_seconds;
    u32 canonical_pending_seconds;

    ClockFilterContext filter;
    SessionContext session_ctx;
    JournalEngine engine;
    PersistenceStats persistence_stats;
    int is_initialized;
    int is_game_active;
} TrackerCore;

int tracker_core_init(TrackerCore *core, const char *db_dir, const char *journals_dir);
int tracker_core_tick(TrackerCore *core);
int tracker_core_flush(TrackerCore *core);
int tracker_core_shutdown(TrackerCore *core);

#ifdef __cplusplus
}
#endif

#endif /* _TRACKER_CORE_H_ */
