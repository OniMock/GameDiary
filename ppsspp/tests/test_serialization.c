/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Serialization & CRC32 Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "journal_serialization.h"

TEST_CASE(test_primitives_le) {
    u8 buf[8];
    memset(buf, 0, sizeof(buf));

    put_le16(buf, 0x1234);
    ASSERT_EQ(buf[0], 0x34);
    ASSERT_EQ(buf[1], 0x12);
    ASSERT_EQ(get_le16(buf), 0x1234);

    put_le32(buf, 0x12345678);
    ASSERT_EQ(buf[0], 0x78);
    ASSERT_EQ(buf[1], 0x56);
    ASSERT_EQ(buf[2], 0x34);
    ASSERT_EQ(buf[3], 0x12);
    ASSERT_EQ(get_le32(buf), 0x12345678);

    put_le64(buf, 0x0123456789ABCDEFULL);
    ASSERT_EQ(buf[0], 0xEF);
    ASSERT_EQ(buf[7], 0x01);
    ASSERT_EQ(get_le64(buf), 0x0123456789ABCDEFULL);
}

TEST_CASE(test_crc32) {
    const char *msg = "123456789";
    /* Standard test vector for IEEE 802.3 CRC32 on "123456789" is 0xCBF43926 */
    u32 crc = crc32_le(0, msg, strlen(msg));
    ASSERT_EQ(crc, 0xCBF43926U);

    u32 crc_wrap = journal_calc_crc32(msg, strlen(msg));
    ASSERT_EQ(crc_wrap, 0xCBF43926U);

    /* Empty buffer test */
    u32 crc_empty = crc32_le(0, NULL, 0);
    ASSERT_EQ(crc_empty, 0);
}

TEST_CASE(test_journal_record_v2_pack_unpack) {
    JournalRecordV2 rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq_num = 42;
    rec.restored_from_seq = 10;
    rec.emu_time_us = 1000000;
    rec.session_id = 999;
    rec.wall_year = 2026;
    rec.wall_month = 11;
    rec.wall_day = 18;
    rec.wall_hour = 21;
    rec.wall_minute = 30;
    rec.wall_second = 0;
    rec.wall_status = 0x01;
    rec.slice_duration_s = 30;
    rec.session_duration_s = 60;
    rec.flags = JRNL_FLAG_NOMINAL;
    rec.session_start_ts = 1700000000;

    u8 raw[64];
    journal_record_v2_pack(&rec, raw);

    JournalRecordV2 out;
    ASSERT_EQ(journal_record_v2_unpack(raw, &out), GDIARY_OK);
    ASSERT_EQ(out.seq_num, 42);
    ASSERT_EQ(out.restored_from_seq, 10);
    ASSERT_EQ(out.emu_time_us, 1000000);
    ASSERT_EQ(out.session_id, 999);
    ASSERT_EQ(out.wall_year, 2026);
    ASSERT_EQ(out.slice_duration_s, 30);
    ASSERT_EQ(out.session_duration_s, 60);
    ASSERT_EQ(out.flags, JRNL_FLAG_NOMINAL);
    ASSERT_EQ(out.session_start_ts, 1700000000);

    /* Corrupt CRC */
    raw[63] ^= 0xFF;
    ASSERT_EQ(journal_record_v2_unpack(raw, &out), GDIARY_ERR_CHECKSUM);

    /* Null args */
    ASSERT_EQ(journal_record_v2_unpack(NULL, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(journal_record_v2_unpack(raw, NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_backup_manifest_pack_unpack) {
    BackupManifest bman;
    memset(&bman, 0, sizeof(bman));
    bman.magic = BACKUP_MANIFEST_MAGIC;
    bman.format_version = 1;
    bman.manifest_size = BACKUP_MANIFEST_SIZE;
    bman.generation_id = 5;
    bman.games_bak_crc = 0x11223344;
    bman.sessions_bak_crc = 0x55667788;
    bman.games_size = 1024;
    bman.sessions_size = 2048;
    bman.creation_timestamp = 1700000000ULL;

    u8 raw[64];
    backup_manifest_pack(&bman, raw);

    BackupManifest out;
    ASSERT_EQ(backup_manifest_unpack(raw, &out), GDIARY_OK);
    ASSERT_EQ(out.magic, BACKUP_MANIFEST_MAGIC);
    ASSERT_EQ(out.generation_id, 5);
    ASSERT_EQ(out.games_bak_crc, 0x11223344);
    ASSERT_EQ(out.sessions_bak_crc, 0x55667788);

    /* Bad magic with valid CRC */
    raw[0] ^= 0xFF;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(backup_manifest_unpack(raw, &out), GDIARY_ERR_CORRUPT);

    /* Bad size with valid CRC */
    backup_manifest_pack(&bman, raw);
    raw[6] = 0x00; /* manifest_size = 0 */
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(backup_manifest_unpack(raw, &out), GDIARY_ERR_UNSUPPORTED_VER);

    /* Bad checksum */
    backup_manifest_pack(&bman, raw);
    raw[60] ^= 0xAA;
    ASSERT_EQ(backup_manifest_unpack(raw, &out), GDIARY_ERR_CHECKSUM);

    /* Null args */
    ASSERT_EQ(backup_manifest_unpack(NULL, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(backup_manifest_unpack(raw, NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_migration_receipt_pack_unpack) {
    MigrationReceipt rcpt;
    memset(&rcpt, 0, sizeof(rcpt));
    rcpt.receipt_magic = MIGRATION_RECEIPT_MAGIC;
    rcpt.format_version = 1;
    rcpt.receipt_size = MIGRATION_RECEIPT_SIZE;
    rcpt.source_v1_crc = 0xAAAABBBB;
    rcpt.source_v1_bytes = 4096;
    rcpt.target_v2_crc = 0xCCCCDDDD;
    rcpt.target_v2_records = 128;
    rcpt.migration_state = TX_STATE_COMMITTED;

    u8 raw[64];
    migration_receipt_pack(&rcpt, raw);

    MigrationReceipt out;
    ASSERT_EQ(migration_receipt_unpack(raw, &out), GDIARY_OK);
    ASSERT_EQ(out.receipt_magic, MIGRATION_RECEIPT_MAGIC);
    ASSERT_EQ(out.source_v1_bytes, 4096);
    ASSERT_EQ(out.migration_state, TX_STATE_COMMITTED);

    /* Bad magic with valid CRC */
    raw[0] ^= 0xFF;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(migration_receipt_unpack(raw, &out), GDIARY_ERR_CORRUPT);

    /* Bad size with valid CRC */
    migration_receipt_pack(&rcpt, raw);
    raw[6] = 32;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(migration_receipt_unpack(raw, &out), GDIARY_ERR_UNSUPPORTED_VER);

    /* Bad checksum */
    migration_receipt_pack(&rcpt, raw);
    raw[63] ^= 0xFF;
    ASSERT_EQ(migration_receipt_unpack(raw, &out), GDIARY_ERR_CHECKSUM);

    ASSERT_EQ(migration_receipt_unpack(NULL, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(migration_receipt_unpack(raw, NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_session_counter_pack_unpack) {
    SessionCounterBlock blk;
    memset(&blk, 0, sizeof(blk));
    blk.magic = SESSION_COUNTER_MAGIC;
    blk.version = 1;
    blk.global_session_seq = 777;
    blk.last_boot_ts = 123456789ULL;

    u8 raw[32];
    session_counter_pack(&blk, raw);

    SessionCounterBlock out;
    ASSERT_EQ(session_counter_unpack(raw, &out), GDIARY_OK);
    ASSERT_EQ(out.magic, SESSION_COUNTER_MAGIC);
    ASSERT_EQ(out.global_session_seq, 777);

    /* Bad magic with valid CRC */
    raw[0] ^= 0xFF;
    put_le32(&raw[28], crc32_le(0, raw, 28));
    ASSERT_EQ(session_counter_unpack(raw, &out), GDIARY_ERR_CORRUPT);

    /* Bad version with valid CRC */
    session_counter_pack(&blk, raw);
    raw[4] = 99;
    put_le32(&raw[28], crc32_le(0, raw, 28));
    ASSERT_EQ(session_counter_unpack(raw, &out), GDIARY_ERR_UNSUPPORTED_VER);

    /* Bad checksum */
    session_counter_pack(&blk, raw);
    raw[30] ^= 0xFF;
    ASSERT_EQ(session_counter_unpack(raw, &out), GDIARY_ERR_CHECKSUM);

    ASSERT_EQ(session_counter_unpack(NULL, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(session_counter_unpack(raw, NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_consolidation_intent_pack_unpack) {
    ConsolidationIntent intent;
    memset(&intent, 0, sizeof(intent));
    intent.intent_magic = CONSOLIDATION_INTENT_MAGIC;
    intent.format_version = 1;
    intent.intent_size = CONSOLIDATION_INTENT_SIZE;
    intent.generation_id = 3;
    intent.target_gen_id = 4;
    intent.transaction_state = TX_STATE_COMMITTED;
    intent.games_tmp_crc = 0x1234;
    intent.sessions_tmp_crc = 0x5678;

    u8 raw[64];
    consolidation_intent_pack(&intent, raw);

    ConsolidationIntent out;
    ASSERT_EQ(consolidation_intent_unpack(raw, &out), GDIARY_OK);
    ASSERT_EQ(out.generation_id, 3);
    ASSERT_EQ(out.target_gen_id, 4);
    ASSERT_EQ(out.transaction_state, TX_STATE_COMMITTED);

    /* Bad magic with valid CRC */
    raw[0] ^= 0xFF;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(consolidation_intent_unpack(raw, &out), GDIARY_ERR_CORRUPT);

    /* Bad size with valid CRC */
    consolidation_intent_pack(&intent, raw);
    raw[6] = 10;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(consolidation_intent_unpack(raw, &out), GDIARY_ERR_UNSUPPORTED_VER);

    /* Bad checksum */
    consolidation_intent_pack(&intent, raw);
    raw[62] ^= 0x55;
    ASSERT_EQ(consolidation_intent_unpack(raw, &out), GDIARY_ERR_CHECKSUM);

    ASSERT_EQ(consolidation_intent_unpack(NULL, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(consolidation_intent_unpack(raw, NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_restore_intent_pack_unpack) {
    RestoreIntent rintent;
    memset(&rintent, 0, sizeof(rintent));
    rintent.intent_magic = RESTORE_INTENT_MAGIC;
    rintent.format_version = 1;
    rintent.intent_size = RESTORE_INTENT_SIZE;
    rintent.target_gen_id = 7;
    rintent.transaction_state = TX_STATE_PREPARED;
    rintent.games_bak_crc = 0x8888;
    rintent.sessions_bak_crc = 0x9999;

    u8 raw[64];
    restore_intent_pack(&rintent, raw);

    RestoreIntent out;
    ASSERT_EQ(restore_intent_unpack(raw, &out), GDIARY_OK);
    ASSERT_EQ(out.target_gen_id, 7);
    ASSERT_EQ(out.transaction_state, TX_STATE_PREPARED);

    /* Bad magic with valid CRC */
    raw[0] ^= 0xFF;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(restore_intent_unpack(raw, &out), GDIARY_ERR_CORRUPT);

    /* Bad size with valid CRC */
    restore_intent_pack(&rintent, raw);
    raw[6] = 20;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(restore_intent_unpack(raw, &out), GDIARY_ERR_UNSUPPORTED_VER);

    /* Bad checksum */
    restore_intent_pack(&rintent, raw);
    raw[63] ^= 0x33;
    ASSERT_EQ(restore_intent_unpack(raw, &out), GDIARY_ERR_CHECKSUM);

    ASSERT_EQ(restore_intent_unpack(NULL, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(restore_intent_unpack(raw, NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_consolidation_manifest_pack_unpack) {
    ConsolidationManifest cman;
    memset(&cman, 0, sizeof(cman));
    cman.manifest_magic = CONSOLIDATION_MANIFEST_MAGIC;
    cman.format_version = 1;
    cman.manifest_size = CONSOLIDATION_MANIFEST_SIZE;
    cman.generation_id = 12;
    cman.games_crc = 0x1111;
    cman.sessions_crc = 0x2222;

    u8 raw[64];
    consolidation_manifest_pack(&cman, raw);

    ConsolidationManifest out;
    ASSERT_EQ(consolidation_manifest_unpack(raw, &out), GDIARY_OK);
    ASSERT_EQ(out.generation_id, 12);
    ASSERT_EQ(out.games_crc, 0x1111);

    /* Bad magic with valid CRC */
    raw[0] ^= 0xFF;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(consolidation_manifest_unpack(raw, &out), GDIARY_ERR_CORRUPT);

    /* Bad size with valid CRC */
    consolidation_manifest_pack(&cman, raw);
    raw[6] = 30;
    put_le32(&raw[60], crc32_le(0, raw, 60));
    ASSERT_EQ(consolidation_manifest_unpack(raw, &out), GDIARY_ERR_UNSUPPORTED_VER);

    /* Bad checksum */
    consolidation_manifest_pack(&cman, raw);
    raw[63] ^= 0x77;
    ASSERT_EQ(consolidation_manifest_unpack(raw, &out), GDIARY_ERR_CHECKSUM);

    ASSERT_EQ(consolidation_manifest_unpack(NULL, &out), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(consolidation_manifest_unpack(raw, NULL), GDIARY_ERR_INVALID_ARG);
}

void run_serialization_tests(void) {
    RUN_TEST(test_primitives_le);
    RUN_TEST(test_crc32);
    RUN_TEST(test_journal_record_v2_pack_unpack);
    RUN_TEST(test_backup_manifest_pack_unpack);
    RUN_TEST(test_migration_receipt_pack_unpack);
    RUN_TEST(test_session_counter_pack_unpack);
    RUN_TEST(test_consolidation_intent_pack_unpack);
    RUN_TEST(test_restore_intent_pack_unpack);
    RUN_TEST(test_consolidation_manifest_pack_unpack);
}
