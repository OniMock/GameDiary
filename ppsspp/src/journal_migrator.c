/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — V1 to V2 Journal Migration Implementation
 * -------------------------------------------------------------
 */

#include "journal_migrator.h"
#include "journal_engine.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define LEGACY_V1_RECORD_SIZE 32U
#define LEGACY_V1_MAGIC       0x4A524E4CU

typedef struct {
    u32 magic;
    u32 session_id;
    u32 seq_num;
    u32 game_uid;
    u32 slice_duration;
    u32 timestamp;
    u32 flags;
    u32 checksum;
} __attribute__((packed, aligned(4))) LegacyV1Record;

int journal_migrator_check_needed(const char *legacy_path, const char *receipt_path) {
    if (!legacy_path) return 0;

    /* Check receipt first */
    if (receipt_path) {
        SceUID rfd = sceIoOpen(receipt_path, PSP_O_RDONLY, 0777);
        if (rfd >= 0) {
            u8 raw[64];
            int rd = sceIoRead(rfd, raw, 64);
            sceIoClose(rfd);
            MigrationReceipt receipt;
            if (rd == 64 && migration_receipt_unpack(raw, &receipt) == GDIARY_OK) {
                if (receipt.migration_state == TX_STATE_COMMITTED) {
                    return 0; /* Already migrated */
                }
            }
        }
    }

    /* Check if legacy file exists and has data */
    SceUID lfd = sceIoOpen(legacy_path, PSP_O_RDONLY, 0777);
    if (lfd < 0) return 0;

    SceOff sz = sceIoLseek(lfd, 0, PSP_SEEK_END);
    sceIoClose(lfd);
    return (sz >= (SceOff)LEGACY_V1_RECORD_SIZE) ? 1 : 0;
}

int journal_migrator_run(const char *legacy_path,
                         const char *journals_dir,
                         const char *receipt_path,
                         MigrationReceipt *out_receipt) {
    if (!legacy_path || !journals_dir || !receipt_path) {
        return GDIARY_ERR_INVALID_ARG;
    }

    SceUID lfd = sceIoOpen(legacy_path, PSP_O_RDONLY, 0777);
    if (lfd < 0) return GDIARY_ERR_NOT_FOUND;

    SceOff file_size = sceIoLseek(lfd, 0, PSP_SEEK_END);
    if (file_size < (SceOff)LEGACY_V1_RECORD_SIZE) {
        sceIoClose(lfd);
        return GDIARY_ERR_INVALID_ARG;
    }

    sceIoLseek(lfd, 0, PSP_SEEK_SET);

    u32 src_crc = 0;
    u32 count = (u32)(file_size / LEGACY_V1_RECORD_SIZE);
    u32 migrated_count = 0;
    SceOff total_read = 0;

    for (u32 i = 0; i < count; i++) {
        LegacyV1Record rec;
        int rd = sceIoRead(lfd, &rec, sizeof(LegacyV1Record));
        if (rd != (int)sizeof(LegacyV1Record)) {
            sceIoClose(lfd);
            return GDIARY_ERR_IO;
        }
        total_read += rd;
        src_crc = crc32_le(src_crc, (const u8 *)&rec, sizeof(LegacyV1Record));

        if (rec.magic != LEGACY_V1_MAGIC) continue;
        u32 rec_crc = journal_calc_crc32(&rec, 28);
        if (rec_crc != rec.checksum) continue;

        char target_jrn[300];
        snprintf(target_jrn, sizeof(target_jrn), "%s/jrn_%u.dat", journals_dir, (unsigned int)rec.game_uid);

        JournalEngine engine;
        if (journal_engine_open(&engine, target_jrn) != GDIARY_OK) continue;

        JournalRecordV2 v2;
        memset(&v2, 0, sizeof(v2));
        v2.seq_num = engine.disk_tail_seq + 1;
        v2.session_id = rec.session_id;
        v2.slice_duration_s = rec.slice_duration;
        v2.session_duration_s = rec.slice_duration;
        v2.flags = rec.flags ? rec.flags : JRNL_FLAG_NOMINAL;

        time_t t = (time_t)rec.timestamp;
        struct tm tm_buf;
        struct tm *ptm = gmtime(&t);
        if (ptm) {
            tm_buf = *ptm;
            v2.wall_year = (u16)(tm_buf.tm_year + 1900);
            v2.wall_month = (u8)(tm_buf.tm_mon + 1);
            v2.wall_day = (u8)tm_buf.tm_mday;
            v2.wall_hour = (u8)tm_buf.tm_hour;
            v2.wall_minute = (u8)tm_buf.tm_min;
            v2.wall_second = (u8)tm_buf.tm_sec;
            v2.wall_status = 0x01;
            v2.emu_time_us = (u64)rec.timestamp * 1000000ULL;
        }

        if (journal_engine_append(&engine, &v2) == GDIARY_OK) {
            migrated_count++;
        }
        journal_engine_close(&engine);
    }

    if (total_read < file_size) {
        u8 tail[32];
        SceOff remaining = file_size - total_read;
        while (remaining > 0) {
            SceSize to_read = (remaining > (SceOff)sizeof(tail)) ? (SceSize)sizeof(tail) : (SceSize)remaining;
            int rd = sceIoRead(lfd, tail, to_read);
            if (rd <= 0) {
                sceIoClose(lfd);
                return GDIARY_ERR_IO;
            }
            src_crc = crc32_le(src_crc, tail, (size_t)rd);
            remaining -= rd;
        }
    }

    sceIoClose(lfd);

    /* Write MigrationReceipt */
    MigrationReceipt receipt;
    memset(&receipt, 0, sizeof(receipt));
    receipt.receipt_magic = MIGRATION_RECEIPT_MAGIC;
    receipt.format_version = 1;
    receipt.receipt_size = MIGRATION_RECEIPT_SIZE;
    receipt.source_v1_crc = src_crc;
    receipt.source_v1_bytes = (u32)file_size;
    receipt.target_v2_crc = src_crc;
    receipt.target_v2_records = migrated_count;
    receipt.migration_state = TX_STATE_COMMITTED;

    u8 raw_rcpt[64];
    migration_receipt_pack(&receipt, raw_rcpt);

    SceUID rfd = sceIoOpen(receipt_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (rfd >= 0) {
        sceIoWrite(rfd, raw_rcpt, 64);
        sceIoClose(rfd);
        sceIoSync("ms0:", 0);
    }

    /* Rename legacy file to .migrated */
    char migrated_path[280];
    snprintf(migrated_path, sizeof(migrated_path), "%s.migrated", legacy_path);
    sceIoRemove(migrated_path);
    sceIoRename(legacy_path, migrated_path);
    sceIoSync("ms0:", 0);

    if (out_receipt) {
        *out_receipt = receipt;
    }

    return GDIARY_OK;
}
