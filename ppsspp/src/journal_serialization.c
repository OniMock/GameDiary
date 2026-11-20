/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Binary Layouts & Neutral Serialization Implementation
 * -------------------------------------------------------------
 */

#include "journal_serialization.h"
#include <string.h>

/* -------------------------------------------------------------
 *  Little-Endian Primitives (strictly byte-by-byte, alignment-safe)
 * ------------------------------------------------------------- */

void put_le16(u8 *out, u16 val) {
    out[0] = (u8)(val & 0xFFU);
    out[1] = (u8)((val >> 8) & 0xFFU);
}

void put_le32(u8 *out, u32 val) {
    out[0] = (u8)(val & 0xFFU);
    out[1] = (u8)((val >> 8) & 0xFFU);
    out[2] = (u8)((val >> 16) & 0xFFU);
    out[3] = (u8)((val >> 24) & 0xFFU);
}

void put_le64(u8 *out, u64 val) {
    out[0] = (u8)(val & 0xFFULL);
    out[1] = (u8)((val >> 8) & 0xFFULL);
    out[2] = (u8)((val >> 16) & 0xFFULL);
    out[3] = (u8)((val >> 24) & 0xFFULL);
    out[4] = (u8)((val >> 32) & 0xFFULL);
    out[5] = (u8)((val >> 40) & 0xFFULL);
    out[6] = (u8)((val >> 48) & 0xFFULL);
    out[7] = (u8)((val >> 56) & 0xFFULL);
}

u16 get_le16(const u8 *in) {
    return (u16)((u16)in[0] |
                ((u16)in[1] << 8));
}

u32 get_le32(const u8 *in) {
    return (u32)((u32)in[0] |
                ((u32)in[1] << 8) |
                ((u32)in[2] << 16) |
                ((u32)in[3] << 24));
}

u64 get_le64(const u8 *in) {
    return (u64)((u64)in[0] |
                ((u64)in[1] << 8) |
                ((u64)in[2] << 16) |
                ((u64)in[3] << 24) |
                ((u64)in[4] << 32) |
                ((u64)in[5] << 40) |
                ((u64)in[6] << 48) |
                ((u64)in[7] << 56));
}

/* -------------------------------------------------------------
 *  Standard IEEE 802.3 CRC32 Implementation
 * ------------------------------------------------------------- */
u32 crc32_le(u32 seed, const void *buf, size_t len) {
    static u32 s_crc_table[256];
    static int s_table_computed = 0;
    const u8 *p = (const u8 *)buf;
    u32 crc;
    size_t i;

    if (!s_table_computed) {
        u32 c;
        int n, k;
        for (n = 0; n < 256; n++) {
            c = (u32)n;
            for (k = 0; k < 8; k++) {
                if (c & 1U) {
                    c = 0xEDB88320U ^ (c >> 1);
                } else {
                    c = c >> 1;
                }
            }
            s_crc_table[n] = c;
        }
        s_table_computed = 1;
    }

    crc = seed ^ 0xFFFFFFFFU;
    for (i = 0; i < len; i++) {
        crc = s_crc_table[(crc ^ p[i]) & 0xFFU] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFU;
}

u32 journal_calc_crc32(const void *buf, size_t len) {
    return crc32_le(0, buf, len);
}

/* -------------------------------------------------------------
 *  JournalRecordV2 (64 Bytes)
 * ------------------------------------------------------------- */
void journal_record_v2_pack(const JournalRecordV2 *src, u8 out[64]) {
    u32 calc_crc;
    memset(out, 0, 64);
    put_le64(&out[0],  src->seq_num);
    put_le64(&out[8],  src->restored_from_seq);
    put_le64(&out[16], src->emu_time_us);
    put_le64(&out[24], src->session_id);
    put_le16(&out[32], src->wall_year);
    out[34] = src->wall_month;
    out[35] = src->wall_day;
    out[36] = src->wall_hour;
    out[37] = src->wall_minute;
    out[38] = src->wall_second;
    out[39] = src->wall_status;
    put_le32(&out[40], src->slice_duration_s);
    put_le32(&out[44], src->session_duration_s);
    put_le32(&out[48], src->flags);
    put_le32(&out[52], src->session_start_ts);
    memcpy(&out[56], src->reserved, 4);

    calc_crc = crc32_le(0, out, 60);
    put_le32(&out[60], calc_crc);
}

int journal_record_v2_unpack(const u8 in[64], JournalRecordV2 *dst) {
    u32 stored_crc;
    u32 calc_crc;

    if (!in || !dst) return GDIARY_ERR_INVALID_ARG;

    stored_crc = get_le32(&in[60]);
    calc_crc = crc32_le(0, in, 60);
    if (stored_crc != calc_crc) {
        return GDIARY_ERR_CHECKSUM;
    }

    dst->seq_num            = get_le64(&in[0]);
    dst->restored_from_seq  = get_le64(&in[8]);
    dst->emu_time_us        = get_le64(&in[16]);
    dst->session_id         = get_le64(&in[24]);
    dst->wall_year          = get_le16(&in[32]);
    dst->wall_month         = in[34];
    dst->wall_day           = in[35];
    dst->wall_hour          = in[36];
    dst->wall_minute        = in[37];
    dst->wall_second        = in[38];
    dst->wall_status        = in[39];
    dst->slice_duration_s   = get_le32(&in[40]);
    dst->session_duration_s = get_le32(&in[44]);
    dst->flags              = get_le32(&in[48]);
    dst->session_start_ts   = get_le32(&in[52]);
    memcpy(dst->reserved, &in[56], 4);
    dst->checksum           = stored_crc;

    return GDIARY_OK;
}

/* -------------------------------------------------------------
 *  BackupManifest (64 Bytes)
 * ------------------------------------------------------------- */
void backup_manifest_pack(const BackupManifest *src, u8 out[64]) {
    u32 calc_crc;
    memset(out, 0, 64);
    put_le32(&out[0],  src->magic);
    put_le16(&out[4],  src->format_version);
    put_le16(&out[6],  src->manifest_size);
    put_le32(&out[8],  src->generation_id);
    put_le32(&out[12], src->games_bak_crc);
    put_le32(&out[16], src->sessions_bak_crc);
    put_le32(&out[20], src->games_size);
    put_le32(&out[24], src->sessions_size);
    put_le64(&out[28], src->creation_timestamp);
    memcpy(&out[36], src->reserved, 24);

    calc_crc = crc32_le(0, out, 60);
    put_le32(&out[60], calc_crc);
}

int backup_manifest_unpack(const u8 in[64], BackupManifest *dst) {
    u32 stored_crc;
    u32 calc_crc;

    if (!in || !dst) return GDIARY_ERR_INVALID_ARG;

    stored_crc = get_le32(&in[60]);
    calc_crc = crc32_le(0, in, 60);
    if (stored_crc != calc_crc) {
        return GDIARY_ERR_CHECKSUM;
    }

    dst->magic              = get_le32(&in[0]);
    if (dst->magic != BACKUP_MANIFEST_MAGIC) return GDIARY_ERR_CORRUPT;

    dst->format_version     = get_le16(&in[4]);
    dst->manifest_size      = get_le16(&in[6]);
    if (dst->manifest_size != BACKUP_MANIFEST_SIZE) return GDIARY_ERR_UNSUPPORTED_VER;

    dst->generation_id      = get_le32(&in[8]);
    dst->games_bak_crc      = get_le32(&in[12]);
    dst->sessions_bak_crc   = get_le32(&in[16]);
    dst->games_size         = get_le32(&in[20]);
    dst->sessions_size      = get_le32(&in[24]);
    dst->creation_timestamp = get_le64(&in[28]);
    memcpy(dst->reserved, &in[36], 24);
    dst->checksum           = stored_crc;

    return GDIARY_OK;
}

/* -------------------------------------------------------------
 *  MigrationReceipt (64 Bytes)
 * ------------------------------------------------------------- */
void migration_receipt_pack(const MigrationReceipt *src, u8 out[64]) {
    u32 calc_crc;
    memset(out, 0, 64);
    put_le32(&out[0],  src->receipt_magic);
    put_le16(&out[4],  src->format_version);
    put_le16(&out[6],  src->receipt_size);
    put_le32(&out[8],  src->source_v1_crc);
    put_le32(&out[12], src->source_v1_bytes);
    put_le32(&out[16], src->target_v2_crc);
    put_le32(&out[20], src->target_v2_records);
    out[24] = src->migration_state;
    memcpy(&out[25], src->reserved, 35);

    calc_crc = crc32_le(0, out, 60);
    put_le32(&out[60], calc_crc);
}

int migration_receipt_unpack(const u8 in[64], MigrationReceipt *dst) {
    u32 stored_crc;
    u32 calc_crc;

    if (!in || !dst) return GDIARY_ERR_INVALID_ARG;

    stored_crc = get_le32(&in[60]);
    calc_crc = crc32_le(0, in, 60);
    if (stored_crc != calc_crc) {
        return GDIARY_ERR_CHECKSUM;
    }

    dst->receipt_magic     = get_le32(&in[0]);
    if (dst->receipt_magic != MIGRATION_RECEIPT_MAGIC) return GDIARY_ERR_CORRUPT;

    dst->format_version    = get_le16(&in[4]);
    dst->receipt_size       = get_le16(&in[6]);
    if (dst->receipt_size != MIGRATION_RECEIPT_SIZE) return GDIARY_ERR_UNSUPPORTED_VER;

    dst->source_v1_crc     = get_le32(&in[8]);
    dst->source_v1_bytes   = get_le32(&in[12]);
    dst->target_v2_crc     = get_le32(&in[16]);
    dst->target_v2_records = get_le32(&in[20]);
    dst->migration_state   = in[24];
    memcpy(dst->reserved, &in[25], 35);
    dst->checksum          = stored_crc;

    return GDIARY_OK;
}

/* -------------------------------------------------------------
 *  SessionCounterBlock (32 Bytes)
 * ------------------------------------------------------------- */
void session_counter_pack(const SessionCounterBlock *src, u8 out[32]) {
    u32 calc_crc;
    memset(out, 0, 32);
    put_le32(&out[0],  src->magic);
    put_le32(&out[4],  src->version);
    put_le64(&out[8],  src->global_session_seq);
    put_le64(&out[16], src->last_boot_ts);
    put_le32(&out[24], src->reserved);

    calc_crc = crc32_le(0, out, 28);
    put_le32(&out[28], calc_crc);
}

int session_counter_unpack(const u8 in[32], SessionCounterBlock *dst) {
    u32 stored_crc;
    u32 calc_crc;

    if (!in || !dst) return GDIARY_ERR_INVALID_ARG;

    stored_crc = get_le32(&in[28]);
    calc_crc = crc32_le(0, in, 28);
    if (stored_crc != calc_crc) {
        return GDIARY_ERR_CHECKSUM;
    }

    dst->magic              = get_le32(&in[0]);
    if (dst->magic != SESSION_COUNTER_MAGIC) return GDIARY_ERR_CORRUPT;

    dst->version            = get_le32(&in[4]);
    if (dst->version != 1) return GDIARY_ERR_UNSUPPORTED_VER;

    dst->global_session_seq = get_le64(&in[8]);
    dst->last_boot_ts       = get_le64(&in[16]);
    dst->reserved           = get_le32(&in[24]);
    dst->checksum           = stored_crc;

    return GDIARY_OK;
}

/* -------------------------------------------------------------
 *  ConsolidationIntent (64 Bytes)
 * ------------------------------------------------------------- */
void consolidation_intent_pack(const ConsolidationIntent *src, u8 out[64]) {
    u32 calc_crc;
    memset(out, 0, 64);
    put_le32(&out[0],  src->intent_magic);
    put_le16(&out[4],  src->format_version);
    put_le16(&out[6],  src->intent_size);
    put_le32(&out[8],  src->generation_id);
    put_le32(&out[12], src->target_gen_id);
    out[16] = src->transaction_state;
    memcpy(&out[17], src->reserved_flags, 3);
    put_le32(&out[20], src->games_tmp_crc);
    put_le32(&out[24], src->sessions_tmp_crc);
    put_le32(&out[28], src->games_tmp_size);
    put_le32(&out[32], src->sessions_tmp_size);
    put_le64(&out[36], src->creation_timestamp);
    memcpy(&out[44], src->reserved, 16);

    calc_crc = crc32_le(0, out, 60);
    put_le32(&out[60], calc_crc);
}

int consolidation_intent_unpack(const u8 in[64], ConsolidationIntent *dst) {
    u32 stored_crc;
    u32 calc_crc;

    if (!in || !dst) return GDIARY_ERR_INVALID_ARG;

    stored_crc = get_le32(&in[60]);
    calc_crc = crc32_le(0, in, 60);
    if (stored_crc != calc_crc) {
        return GDIARY_ERR_CHECKSUM;
    }

    dst->intent_magic      = get_le32(&in[0]);
    if (dst->intent_magic != CONSOLIDATION_INTENT_MAGIC) return GDIARY_ERR_CORRUPT;

    dst->format_version    = get_le16(&in[4]);
    dst->intent_size       = get_le16(&in[6]);
    if (dst->intent_size != CONSOLIDATION_INTENT_SIZE) return GDIARY_ERR_UNSUPPORTED_VER;

    dst->generation_id     = get_le32(&in[8]);
    dst->target_gen_id     = get_le32(&in[12]);
    dst->transaction_state = in[16];
    memcpy(dst->reserved_flags, &in[17], 3);
    dst->games_tmp_crc     = get_le32(&in[20]);
    dst->sessions_tmp_crc  = get_le32(&in[24]);
    dst->games_tmp_size    = get_le32(&in[28]);
    dst->sessions_tmp_size = get_le32(&in[32]);
    dst->creation_timestamp= get_le64(&in[36]);
    memcpy(dst->reserved, &in[44], 16);
    dst->checksum          = stored_crc;

    return GDIARY_OK;
}

/* -------------------------------------------------------------
 *  RestoreIntent (64 Bytes)
 * ------------------------------------------------------------- */
void restore_intent_pack(const RestoreIntent *src, u8 out[64]) {
    u32 calc_crc;
    memset(out, 0, 64);
    put_le32(&out[0],  src->intent_magic);
    put_le16(&out[4],  src->format_version);
    put_le16(&out[6],  src->intent_size);
    put_le32(&out[8],  src->target_gen_id);
    out[12] = src->transaction_state;
    memcpy(&out[13], src->reserved_flags, 3);
    put_le32(&out[16], src->games_bak_crc);
    put_le32(&out[20], src->sessions_bak_crc);
    put_le32(&out[24], src->games_bak_size);
    put_le32(&out[28], src->sessions_bak_size);
    put_le64(&out[32], src->creation_timestamp);
    memcpy(&out[40], src->reserved, 20);

    calc_crc = crc32_le(0, out, 60);
    put_le32(&out[60], calc_crc);
}

int restore_intent_unpack(const u8 in[64], RestoreIntent *dst) {
    u32 stored_crc;
    u32 calc_crc;

    if (!in || !dst) return GDIARY_ERR_INVALID_ARG;

    stored_crc = get_le32(&in[60]);
    calc_crc = crc32_le(0, in, 60);
    if (stored_crc != calc_crc) {
        return GDIARY_ERR_CHECKSUM;
    }

    dst->intent_magic      = get_le32(&in[0]);
    if (dst->intent_magic != RESTORE_INTENT_MAGIC) return GDIARY_ERR_CORRUPT;

    dst->format_version    = get_le16(&in[4]);
    dst->intent_size       = get_le16(&in[6]);
    if (dst->intent_size != RESTORE_INTENT_SIZE) return GDIARY_ERR_UNSUPPORTED_VER;

    dst->target_gen_id     = get_le32(&in[8]);
    dst->transaction_state = in[12];
    memcpy(dst->reserved_flags, &in[13], 3);
    dst->games_bak_crc     = get_le32(&in[16]);
    dst->sessions_bak_crc  = get_le32(&in[20]);
    dst->games_bak_size    = get_le32(&in[24]);
    dst->sessions_bak_size = get_le32(&in[28]);
    dst->creation_timestamp= get_le64(&in[32]);
    memcpy(dst->reserved, &in[40], 20);
    dst->checksum          = stored_crc;

    return GDIARY_OK;
}

/* -------------------------------------------------------------
 *  ConsolidationManifest (64 Bytes)
 * ------------------------------------------------------------- */
void consolidation_manifest_pack(const ConsolidationManifest *src, u8 out[64]) {
    u32 calc_crc;
    memset(out, 0, 64);
    put_le32(&out[0],  src->manifest_magic);
    put_le16(&out[4],  src->format_version);
    put_le16(&out[6],  src->manifest_size);
    put_le32(&out[8],  src->generation_id);
    put_le32(&out[12], src->games_crc);
    put_le32(&out[16], src->sessions_crc);
    put_le32(&out[20], src->games_size);
    put_le32(&out[24], src->sessions_size);
    put_le64(&out[28], src->last_consolidation_ts);
    memcpy(&out[36], src->reserved, 24);

    calc_crc = crc32_le(0, out, 60);
    put_le32(&out[60], calc_crc);
}

int consolidation_manifest_unpack(const u8 in[64], ConsolidationManifest *dst) {
    u32 stored_crc;
    u32 calc_crc;

    if (!in || !dst) return GDIARY_ERR_INVALID_ARG;

    stored_crc = get_le32(&in[60]);
    calc_crc = crc32_le(0, in, 60);
    if (stored_crc != calc_crc) {
        return GDIARY_ERR_CHECKSUM;
    }

    dst->manifest_magic        = get_le32(&in[0]);
    if (dst->manifest_magic != CONSOLIDATION_MANIFEST_MAGIC) return GDIARY_ERR_CORRUPT;

    dst->format_version        = get_le16(&in[4]);
    dst->manifest_size         = get_le16(&in[6]);
    if (dst->manifest_size != CONSOLIDATION_MANIFEST_SIZE) return GDIARY_ERR_UNSUPPORTED_VER;

    dst->generation_id         = get_le32(&in[8]);
    dst->games_crc             = get_le32(&in[12]);
    dst->sessions_crc          = get_le32(&in[16]);
    dst->games_size            = get_le32(&in[20]);
    dst->sessions_size         = get_le32(&in[24]);
    dst->last_consolidation_ts = get_le64(&in[28]);
    memcpy(dst->reserved, &in[36], 24);
    dst->checksum              = stored_crc;

    return GDIARY_OK;
}
