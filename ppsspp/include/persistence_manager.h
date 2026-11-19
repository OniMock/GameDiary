#ifndef _PERSISTENCE_MANAGER_H_
#define _PERSISTENCE_MANAGER_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Strict 7-Step Persistence Manager
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "journal_serialization.h"
#include "journal_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    u64 records_written;
    u64 bytes_written;
    u32 write_failures;
    u32 sync_failures;
} PersistenceStats;

/* Executes 7-step persistence protocol, updating in_out_mem_seq ONLY on confirmed sync */
int persistence_manager_commit_record(JournalEngine *engine,
                                      u64 *in_out_mem_seq,
                                      const JournalRecordV2 *record_to_write,
                                      PersistenceStats *stats);

#ifdef __cplusplus
}
#endif

#endif /* _PERSISTENCE_MANAGER_H_ */
