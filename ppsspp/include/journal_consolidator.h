#ifndef _JOURNAL_CONSOLIDATOR_H_
#define _JOURNAL_CONSOLIDATOR_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Journal Consolidation & Database Sync Engine
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "journal_serialization.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char db_dir[160];
    char journals_dir[160];
    u32 current_generation;
    u64 last_consolidation_ts;
    u32 sessions_consolidated;
    u32 games_updated;
} ConsolidatorContext;

/* Initialize consolidator paths */
int  journal_consolidator_init(ConsolidatorContext *ctx, const char *db_dir, const char *journals_dir);

/* Verify ENOSPC before starting consolidation */
int  journal_consolidator_check_space(const ConsolidatorContext *ctx);

/* Read-only inspection: returns 1 if any valid journal has unconsolidated sessions
 * or needs torn-tail repair, 0 if up-to-date, or <0 on invalid args/I/O error.
 * Never modifies any file on disk. */
int  journal_consolidator_has_pending_work(const char *db_dir, const char *journals_dir);

/* Execute generation consolidation of all journals into games.dat and sessions.dat */
int  journal_consolidator_run(ConsolidatorContext *ctx);

/* Helper to validate and adopt legitimate external additions from PSP Homebrew */
int  journal_consolidator_check_psp_additions(const char *sessions_path,
                                              u32 expected_crc,
                                              u32 *out_updated_crc,
                                              int *out_has_legitimate_additions);

#ifdef __cplusplus
}
#endif

#endif /* _JOURNAL_CONSOLIDATOR_H_ */
