#ifndef _JOURNAL_ENGINE_H_
#define _JOURNAL_ENGINE_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Append-Only Journal Engine
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "journal_serialization.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char journal_path[256];
    SceUID fd;
    u64 disk_tail_seq;
    u64 total_valid_records;
    JournalRecordV2 last_valid_record;
    int is_open;
} JournalEngine;

int  journal_engine_open(JournalEngine *engine, const char *path);
void journal_engine_close(JournalEngine *engine);

/* Scans the journal file, validates records, handles torn-writes, and locates disk tail */
int  journal_engine_scan_and_recover_tail(JournalEngine *engine);

/* Append single canonical record with immediate flush */
int  journal_engine_append(JournalEngine *engine, const JournalRecordV2 *rec);

/* Read record at specified 0-based index */
int  journal_engine_read_at(JournalEngine *engine, u64 record_index, JournalRecordV2 *out_rec);

/* Truncate file physically to a given count of valid records */
int  journal_engine_truncate_to_record_count(JournalEngine *engine, u64 record_count);

#ifdef __cplusplus
}
#endif

#endif /* _JOURNAL_ENGINE_H_ */
