/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Append-Only Journal Engine Implementation
 * -------------------------------------------------------------
 */

#include "journal_engine.h"
#include <string.h>
#include <stdio.h>

int journal_engine_open(JournalEngine *engine, const char *path) {
    if (!engine || !path) return GDIARY_ERR_INVALID_ARG;
    memset(engine, 0, sizeof(JournalEngine));

    strncpy(engine->journal_path, path, sizeof(engine->journal_path) - 1);
    engine->fd = -1;

    SceUID fd = sceIoOpen(engine->journal_path, PSP_O_RDWR | PSP_O_CREAT, 0777);
    if (fd < 0) {
        return GDIARY_ERR_IO;
    }
    engine->fd = fd;
    engine->is_open = 1;
    return journal_engine_scan_and_recover_tail(engine);
}

void journal_engine_close(JournalEngine *engine) {
    if (!engine || !engine->is_open) return;
    if (engine->fd >= 0) {
        sceIoSync("ms0:", 0);
        sceIoClose(engine->fd);
        engine->fd = -1;
    }
    engine->is_open = 0;
}

int journal_engine_truncate_to_record_count(JournalEngine *engine, u64 record_count) {
    if (!engine || !engine->is_open) return GDIARY_ERR_INVALID_ARG;
    if (engine->fd < 0) return GDIARY_ERR_IO;

    SceOff target_size = (SceOff)(record_count * 64ULL);
    SceOff cur_size = sceIoLseek(engine->fd, 0, PSP_SEEK_END);
    if (cur_size <= target_size) {
        return GDIARY_OK;
    }

    /* PSP / PPSSPP file truncation via read/rewrite of prefix */
    sceIoClose(engine->fd);
    engine->fd = -1;

    SceUID rfd = sceIoOpen(engine->journal_path, PSP_O_RDONLY, 0777);
    if (rfd < 0) return GDIARY_ERR_IO;

    char tmp_path[280];
    snprintf(tmp_path, sizeof(tmp_path), "%s.trunc.tmp", engine->journal_path);
    SceUID wfd = sceIoOpen(tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (wfd < 0) {
        sceIoClose(rfd);
        engine->fd = sceIoOpen(engine->journal_path, PSP_O_RDWR, 0777);
        return GDIARY_ERR_IO;
    }

    u8 buf[256];
    SceOff copied = 0;
    while (copied < target_size) {
        SceSize to_read = sizeof(buf);
        if ((target_size - copied) < (SceOff)to_read) {
            to_read = (SceSize)(target_size - copied);
        }
        int rd = sceIoRead(rfd, buf, to_read);
        if (rd <= 0) break;
        int wr = sceIoWrite(wfd, buf, (SceSize)rd);
        if (wr != rd) break;
        copied += rd;
    }

    sceIoClose(rfd);
    sceIoClose(wfd);

    if (copied == target_size) {
        sceIoRemove(engine->journal_path);
        sceIoRename(tmp_path, engine->journal_path);
        sceIoSync("ms0:", 0);
    } else {
        sceIoRemove(tmp_path);
    }

    engine->fd = sceIoOpen(engine->journal_path, PSP_O_RDWR, 0777);
    return (engine->fd >= 0) ? GDIARY_OK : GDIARY_ERR_IO;
}

int journal_engine_scan_and_recover_tail(JournalEngine *engine) {
    if (!engine || !engine->is_open) return GDIARY_ERR_INVALID_ARG;
    if (engine->fd < 0) {
        engine->fd = sceIoOpen(engine->journal_path, PSP_O_RDWR | PSP_O_CREAT, 0777);
        if (engine->fd < 0) return GDIARY_ERR_IO;
    }

    SceOff file_size = sceIoLseek(engine->fd, 0, PSP_SEEK_END);
    if (file_size < 0) {
        /* fd may be stale after Load State, attempt reopen */
        sceIoClose(engine->fd);
        engine->fd = sceIoOpen(engine->journal_path, PSP_O_RDWR | PSP_O_CREAT, 0777);
        if (engine->fd < 0) return GDIARY_ERR_IO;
        file_size = sceIoLseek(engine->fd, 0, PSP_SEEK_END);
        if (file_size < 0) return GDIARY_ERR_IO;
    }

    if (file_size == 0) {
        engine->disk_tail_seq = 0;
        engine->total_valid_records = 0;
        memset(&engine->last_valid_record, 0, sizeof(JournalRecordV2));
        return GDIARY_OK;
    }

    u64 records_candidate = (u64)(file_size / 64ULL);
    u64 valid_records = 0;
    JournalRecordV2 last_rec;
    memset(&last_rec, 0, sizeof(last_rec));

    sceIoLseek(engine->fd, 0, PSP_SEEK_SET);
    u8 raw[64];
    for (u64 i = 0; i < records_candidate; i++) {
        int r = sceIoRead(engine->fd, raw, 64);
        if (r != 64) break;

        JournalRecordV2 cur;
        if (journal_record_v2_unpack(raw, &cur) != GDIARY_OK) {
            /* Corrupted record found! Stop scanning here */
            break;
        }
        last_rec = cur;
        valid_records++;
    }

    /* Check if file has torn write or trailing garbage */
    if (file_size != (SceOff)(valid_records * 64ULL)) {
        /* Truncate file physically back to valid records */
        journal_engine_truncate_to_record_count(engine, valid_records);
    }

    engine->total_valid_records = valid_records;
    engine->last_valid_record = last_rec;
    engine->disk_tail_seq = last_rec.seq_num;

    return GDIARY_OK;
}

int journal_engine_append(JournalEngine *engine, const JournalRecordV2 *rec) {
    if (!engine || !engine->is_open || !rec) return GDIARY_ERR_INVALID_ARG;
    if (engine->fd < 0) return GDIARY_ERR_IO;

    u8 raw[64];
    journal_record_v2_pack(rec, raw);

    sceIoLseek(engine->fd, 0, PSP_SEEK_END);
    int wr = sceIoWrite(engine->fd, raw, 64);
    if (wr != 64) {
        return GDIARY_ERR_IO;
    }
    int sync_res = sceIoSync("ms0:", 0);
    if (sync_res < 0) {
        return GDIARY_ERR_IO;
    }

    engine->disk_tail_seq = rec->seq_num;
    engine->total_valid_records++;
    engine->last_valid_record = *rec;
    return GDIARY_OK;
}

int journal_engine_read_at(JournalEngine *engine, u64 record_index, JournalRecordV2 *out_rec) {
    if (!engine || !engine->is_open || !out_rec) return GDIARY_ERR_INVALID_ARG;
    if (engine->fd < 0) return GDIARY_ERR_IO;

    SceOff offset = (SceOff)(record_index * 64ULL);
    SceOff sk = sceIoLseek(engine->fd, offset, PSP_SEEK_SET);
    if (sk != offset) return GDIARY_ERR_IO;

    u8 raw[64];
    int rd = sceIoRead(engine->fd, raw, 64);
    if (rd != 64) return GDIARY_ERR_IO;

    return journal_record_v2_unpack(raw, out_rec);
}
