#ifndef _JOURNAL_SERIALIZATION_H_
#define _JOURNAL_SERIALIZATION_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Binary Layouts & Neutral Serialization
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------
 *  Data Structures (Canonical In-Memory Representations)
 * ------------------------------------------------------------- */

typedef struct {
    u64 seq_num;
    u64 restored_from_seq;
    u64 emu_time_us;
    u64 session_id;
    u16 wall_year;
    u8  wall_month;
    u8  wall_day;
    u8  wall_hour;
    u8  wall_minute;
    u8  wall_second;
    u8  wall_status;
    u32 slice_duration_s;
    u32 session_duration_s;
    u32 flags;
    u32 session_start_ts;
    u8  reserved[4];
    u32 checksum;
} JournalRecordV2;

typedef struct {
    u32 magic;
    u16 format_version;
    u16 manifest_size;
    u32 generation_id;
    u32 games_bak_crc;
    u32 sessions_bak_crc;
    u32 games_size;
    u32 sessions_size;
    u64 creation_timestamp;
    u8  reserved[24];
    u32 checksum;
} BackupManifest;

typedef struct {
    u32 receipt_magic;
    u16 format_version;
    u16 receipt_size;
    u32 source_v1_crc;
    u32 source_v1_bytes;
    u32 target_v2_crc;
    u32 target_v2_records;
    u8  migration_state;
    u8  reserved[35];
    u32 checksum;
} MigrationReceipt;

typedef struct {
    u32 magic;
    u32 version;
    u64 global_session_seq;
    u64 last_boot_ts;
    u32 reserved;
    u32 checksum;
} SessionCounterBlock;

typedef struct {
    u32 intent_magic;
    u16 format_version;
    u16 intent_size;
    u32 generation_id;
    u32 target_gen_id;
    u8  transaction_state;
    u8  reserved_flags[3];
    u32 games_tmp_crc;
    u32 sessions_tmp_crc;
    u32 games_tmp_size;
    u32 sessions_tmp_size;
    u64 creation_timestamp;
    u8  reserved[16];
    u32 checksum;
} ConsolidationIntent;

typedef struct {
    u32 intent_magic;
    u16 format_version;
    u16 intent_size;
    u32 target_gen_id;
    u8  transaction_state;
    u8  reserved_flags[3];
    u32 games_bak_crc;
    u32 sessions_bak_crc;
    u32 games_bak_size;
    u32 sessions_bak_size;
    u64 creation_timestamp;
    u8  reserved[20];
    u32 checksum;
} RestoreIntent;

typedef struct {
    u32 manifest_magic;
    u16 format_version;
    u16 manifest_size;
    u32 generation_id;
    u32 games_crc;
    u32 sessions_crc;
    u32 games_size;
    u32 sessions_size;
    u64 last_consolidation_ts;
    u8  reserved[24];
    u32 checksum;
} ConsolidationManifest;

/* -------------------------------------------------------------
 *  Primitive Little-Endian Packing Helpers
 * ------------------------------------------------------------- */
void put_le16(u8 *out, u16 val);
void put_le32(u8 *out, u32 val);
void put_le64(u8 *out, u64 val);

u16 get_le16(const u8 *in);
u32 get_le32(const u8 *in);
u64 get_le64(const u8 *in);

/* Standard IEEE 802.3 CRC32 */
u32 crc32_le(u32 seed, const void *buf, size_t len);
u32 journal_calc_crc32(const void *buf, size_t len);

/* -------------------------------------------------------------
 *  Serialization / Deserialization Functions
 * ------------------------------------------------------------- */
void journal_record_v2_pack(const JournalRecordV2 *src, u8 out[64]);
int  journal_record_v2_unpack(const u8 in[64], JournalRecordV2 *dst);

void backup_manifest_pack(const BackupManifest *src, u8 out[64]);
int  backup_manifest_unpack(const u8 in[64], BackupManifest *dst);

void migration_receipt_pack(const MigrationReceipt *src, u8 out[64]);
int  migration_receipt_unpack(const u8 in[64], MigrationReceipt *dst);

void session_counter_pack(const SessionCounterBlock *src, u8 out[32]);
int  session_counter_unpack(const u8 in[32], SessionCounterBlock *dst);

void consolidation_intent_pack(const ConsolidationIntent *src, u8 out[64]);
int  consolidation_intent_unpack(const u8 in[64], ConsolidationIntent *dst);

void restore_intent_pack(const RestoreIntent *src, u8 out[64]);
int  restore_intent_unpack(const u8 in[64], RestoreIntent *dst);

void consolidation_manifest_pack(const ConsolidationManifest *src, u8 out[64]);
int  consolidation_manifest_unpack(const u8 in[64], ConsolidationManifest *dst);

#ifdef __cplusplus
}
#endif

#endif /* _JOURNAL_SERIALIZATION_H_ */
