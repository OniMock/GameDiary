/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Strict 7-Step Persistence Manager Implementation
 * -------------------------------------------------------------
 */

#include "persistence_manager.h"
#include <string.h>

int persistence_manager_commit_record(JournalEngine *engine,
                                      u64 *in_out_mem_seq,
                                      const JournalRecordV2 *record_to_write,
                                      PersistenceStats *stats) {
    if (!engine || !in_out_mem_seq || !record_to_write) {
        return GDIARY_ERR_INVALID_ARG;
    }

    /* Step 1 & 2: Pack and compute CRC32 */
    u8 raw[64];
    journal_record_v2_pack(record_to_write, raw);

    if (engine->fd < 0) {
        if (stats) stats->write_failures++;
        return GDIARY_ERR_IO;
    }

    /* Step 3: Write */
    sceIoLseek(engine->fd, 0, PSP_SEEK_END);
    int wr = sceIoWrite(engine->fd, raw, 64);

    /* Step 4: Handle partial / failed write */
    if (wr != 64) {
        if (stats) stats->write_failures++;
        /* Roll back physical file pointer to last known valid record */
        sceIoLseek(engine->fd, (SceOff)(engine->disk_tail_seq * 64ULL), PSP_SEEK_SET);
        /* GOLDEN RULE: mem_seq is NOT advanced! */
        return GDIARY_ERR_IO;
    }

    /* Step 5: Sync to host filesystem */
    int sync_res = sceIoSync("ms0:", 0);

    /* Step 6: Verify sync */
    if (sync_res < 0) {
        if (stats) stats->sync_failures++;
        /* In-memory sequence does NOT advance without confirmed sync! */
        return GDIARY_ERR_IO;
    }

    /* Step 7: Update in-memory state ONLY AFTER confirmed physical write and sync */
    *in_out_mem_seq = record_to_write->seq_num;
    engine->disk_tail_seq = record_to_write->seq_num;
    engine->total_valid_records++;
    engine->last_valid_record = *record_to_write;

    if (stats) {
        stats->records_written++;
        stats->bytes_written += 64;
    }

    return GDIARY_OK;
}
