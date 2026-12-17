/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Transactional Import, Zero-Malloc Recovery
 *  & Unlimited-Game Streaming Consolidation Regression Suite
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "mock_pspkernel.h"
#include "common/db_schema.h"
#include "common/db_tx_recovery.h"
#include "recovery_manager.h"
#include "journal_consolidator.h"
#include "journal_engine.h"
#include "journal_serialization.h"
#include "tracker_core.h"
#include "game_detector.h"
#include "clock_provider.h"
#include <string.h>
#include <stdio.h>
#include <stddef.h>

static u32 test_fnv1a(const void *data, size_t len, size_t skip_offset) {
    const u8 *b = (const u8 *)data;
    u32 h = 0x811C9DC5U;
    for (size_t i = 0; i < len; ++i) {
        if (i >= skip_offset && i < skip_offset + 4U) continue;
        h ^= b[i];
        h *= 0x01000193U;
    }
    return h;
}

static void helper_write_db_files(const char *games_path,
                                  const char *sessions_path,
                                  u32 num_games,
                                  u32 num_sessions,
                                  u32 gen_id,
                                  u32 uid_stride,
                                  const char *id_prefix) {
    /* Write sessions first to compute CRC */
    SceUID sfd = sceIoOpen(sessions_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (sfd >= 0) {
        SessionEntry se;
        for (u32 s = 0; s < num_sessions; ++s) {
            u32 g_idx = (num_games > 0) ? (s % num_games) : 0;
            se.game_uid  = 1U + g_idx * uid_stride;
            se.duration  = 120U + (s % 600U);
            se.timestamp = 1700000000U + s * 100U;
            sceIoWrite(sfd, &se, sizeof(se));
        }
        sceIoClose(sfd);
    }

    u32 sess_crc = 0;
    db_tx_calc_file_crc(sessions_path, &sess_crc, NULL);

    GameRegistryHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic       = GAMEDIARY_MAGIC;
    hdr.version     = DB_VERSION;
    hdr.num_entries = num_games;
    hdr.next_uid    = (num_games > 0) ? (1U + (num_games - 1U) * uid_stride + 1U) : 1U;
    hdr.ready_flag  = GAMEDIARY_MAGIC;
    hdr.reserved[0] = gen_id;
    hdr.reserved[1] = (gen_id > 0) ? sess_crc : 0U;
    hdr.checksum    = test_fnv1a(&hdr, sizeof(hdr), offsetof(GameRegistryHeader, checksum));

    SceUID gfd = sceIoOpen(games_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (gfd >= 0) {
        sceIoWrite(gfd, &hdr, sizeof(hdr));
        GameEntry ge;
        for (u32 i = 0; i < num_games; ++i) {
            memset(&ge, 0, sizeof(ge));
            ge.uid = 1U + i * uid_stride;
            snprintf(ge.game_id, sizeof(ge.game_id), "%s%05u", id_prefix, (unsigned int)i);
            snprintf(ge.game_name, sizeof(ge.game_name), "Test Game %u", (unsigned int)i);
            snprintf(ge.apitype_str, sizeof(ge.apitype_str), "0x120");
            ge.category = 0;
            sceIoWrite(gfd, &ge, sizeof(ge));
        }
        sceIoWrite(gfd, &hdr, sizeof(hdr));
        sceIoClose(gfd);
    }
}

static void helper_write_gen_manifests(const char *db, u32 gen_id) {
    char gp[256], sp[256], gbak[256], sbak[256], bmanp[256], cmanp[256];
    snprintf(gp, sizeof(gp), "%s/games.dat", db);
    snprintf(sp, sizeof(sp), "%s/sessions.dat", db);
    snprintf(gbak, sizeof(gbak), "%s/games.gen_%u.bak", db, (unsigned int)gen_id);
    snprintf(sbak, sizeof(sbak), "%s/sessions.gen_%u.bak", db, (unsigned int)gen_id);
    snprintf(bmanp, sizeof(bmanp), "%s/backup.manifest", db);
    snprintf(cmanp, sizeof(cmanp), "%s/consolidation.manifest", db);

    /* Copy to gen backup */
    size_t gsz = mock_vfs_get_file_size(gp);
    size_t ssz = mock_vfs_get_file_size(sp);
    u8 *gbuf = (u8 *)mock_malloc(gsz > 0 ? gsz : 1);
    u8 *sbuf = (u8 *)mock_malloc(ssz > 0 ? ssz : 1);
    mock_vfs_read_file(gp, gbuf, gsz, NULL);
    mock_vfs_read_file(sp, sbuf, ssz, NULL);
    mock_vfs_write_file(gbak, gbuf, gsz);
    mock_vfs_write_file(sbak, sbuf, ssz);
    mock_free(gbuf);
    mock_free(sbuf);

    u32 gcrc = 0, scrc = 0, gs = 0, ss = 0;
    db_tx_calc_file_crc(gbak, &gcrc, &gs);
    db_tx_calc_file_crc(sbak, &scrc, &ss);

    BackupManifest bman;
    memset(&bman, 0, sizeof(bman));
    bman.magic = BACKUP_MANIFEST_MAGIC;
    bman.format_version = 1;
    bman.manifest_size = BACKUP_MANIFEST_SIZE;
    bman.generation_id = gen_id;
    bman.games_bak_crc = gcrc;
    bman.sessions_bak_crc = scrc;
    bman.games_size = gs;
    bman.sessions_size = ss;
    bman.creation_timestamp = 1700000000ULL;
    u8 raw[64];
    backup_manifest_pack(&bman, raw);
    mock_vfs_write_file(bmanp, raw, 64);

    ConsolidationManifest cman;
    memset(&cman, 0, sizeof(cman));
    cman.manifest_magic = CONSOLIDATION_MANIFEST_MAGIC;
    cman.format_version = 1;
    cman.manifest_size = CONSOLIDATION_MANIFEST_SIZE;
    cman.generation_id = gen_id;
    cman.games_crc = gcrc;
    cman.sessions_crc = scrc;
    cman.games_size = gs;
    cman.sessions_size = ss;
    cman.last_consolidation_ts = 1700000000ULL;
    consolidation_manifest_pack(&cman, raw);
    mock_vfs_write_file(cmanp, raw, 64);
}

static void helper_write_journal(const char *jr, const char *disc_id, u64 sid, u32 dur_s, u32 start_ts) {
    char jp[256];
    snprintf(jp, sizeof(jp), "%s/jrn_%s.dat", jr, disc_id);
    JournalRecordV2 rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq_num = 1;
    rec.session_id = sid;
    rec.slice_duration_s = dur_s;
    rec.session_duration_s = dur_s;
    rec.session_start_ts = start_ts;
    rec.flags = JRNL_FLAG_NOMINAL;
    u8 raw[64];
    journal_record_v2_pack(&rec, raw);
    mock_vfs_write_file(jp, raw, 64);
}

/* 1. ImportIntent Binary Layout, Offsets, Golden Bytes, CRC & Error Cases */
static void test_import_intent_binary_layout_and_validation(void) {
    ASSERT_EQ(sizeof(ImportIntent), 64U);
    ASSERT_EQ(offsetof(ImportIntent, intent_magic), 0U);
    ASSERT_EQ(offsetof(ImportIntent, format_version), 4U);
    ASSERT_EQ(offsetof(ImportIntent, intent_size), 6U);
    ASSERT_EQ(offsetof(ImportIntent, tx_id), 8U);
    ASSERT_EQ(offsetof(ImportIntent, transaction_state), 12U);
    ASSERT_EQ(offsetof(ImportIntent, has_preimport_backup), 13U);
    ASSERT_EQ(offsetof(ImportIntent, games_tmp_crc), 16U);
    ASSERT_EQ(offsetof(ImportIntent, sessions_tmp_crc), 20U);
    ASSERT_EQ(offsetof(ImportIntent, games_tmp_size), 24U);
    ASSERT_EQ(offsetof(ImportIntent, sessions_tmp_size), 28U);
    ASSERT_EQ(offsetof(ImportIntent, pre_games_crc), 32U);
    ASSERT_EQ(offsetof(ImportIntent, pre_sessions_crc), 36U);
    ASSERT_EQ(offsetof(ImportIntent, pre_games_size), 40U);
    ASSERT_EQ(offsetof(ImportIntent, pre_sessions_size), 44U);
    ASSERT_EQ(offsetof(ImportIntent, creation_timestamp), 48U);
    ASSERT_EQ(offsetof(ImportIntent, target_gen_id), 56U);
    ASSERT_EQ(offsetof(ImportIntent, checksum), 60U);

    ImportIntent src, dst;
    memset(&src, 0, sizeof(src));
    src.intent_magic = IMPORT_INTENT_MAGIC;
    src.format_version = IMPORT_INTENT_VER;
    src.intent_size = IMPORT_INTENT_SIZE;
    src.tx_id = 0x11223344U;
    src.transaction_state = DB_TX_STATE_COMMITTED;
    src.has_preimport_backup = 1;
    src.games_tmp_crc = 0xAABBCCDDU;
    src.sessions_tmp_crc = 0x55667788U;
    src.games_tmp_size = 34144U;
    src.sessions_tmp_size = 10932U;
    src.pre_games_crc = 0x12345678U;
    src.pre_sessions_crc = 0x9ABCDEF0U;
    src.pre_games_size = 448U;
    src.pre_sessions_size = 120U;
    src.creation_timestamp = 0x0000000067600000ULL;
    src.target_gen_id = 5U;

    u8 raw[64];
    db_tx_import_intent_pack(&src, raw);
    ASSERT_EQ(raw[0], 0x54U); /* 'T' */
    ASSERT_EQ(raw[1], 0x50U); /* 'P' */
    ASSERT_EQ(raw[2], 0x4DU); /* 'M' */
    ASSERT_EQ(raw[3], 0x49U); /* 'I' */
    ASSERT_EQ(db_tx_import_intent_unpack(raw, &dst), DB_TX_OK);
    ASSERT_EQ(dst.tx_id, 0x11223344U);
    ASSERT_EQ(dst.target_gen_id, 5U);
    ASSERT_EQ(dst.games_tmp_size, 34144U);
    ASSERT_EQ(dst.sessions_tmp_size, 10932U);

    /* Bit flip -> checksum error */
    u8 bad[64];
    memcpy(bad, raw, 64);
    bad[16] ^= 0x01U;
    ASSERT_EQ(db_tx_import_intent_unpack(bad, &dst), DB_TX_ERR_CHECKSUM);

    /* Bad version -> unsupported ver */
    ImportIntent bad_ver = src;
    bad_ver.format_version = 99;
    db_tx_import_intent_pack(&bad_ver, bad);
    ASSERT_EQ(db_tx_import_intent_unpack(bad, &dst), DB_TX_ERR_UNSUPPORTED_VER);

    /* Bad magic -> corrupt */
    ImportIntent bad_mag = src;
    bad_mag.intent_magic = 0xDEADBEEFU;
    db_tx_import_intent_pack(&bad_mag, bad);
    ASSERT_EQ(db_tx_import_intent_unpack(bad, &dst), DB_TX_ERR_CORRUPT);

    /* tx_id == 0 -> corrupt */
    ImportIntent bad_tx = src;
    bad_tx.tx_id = 0;
    db_tx_import_intent_pack(&bad_tx, bad);
    ASSERT_EQ(db_tx_import_intent_unpack(bad, &dst), DB_TX_ERR_CORRUPT);
}

/* 2. End-to-End Real User Regression: Gen 4 (4 games, 10 sessions, 5 journals)
 *    -> Import 355 games / 911 sessions -> PRX Boot (with OOM!) -> Track New Game
 *    -> Shutdown Consolidation -> Verify 356 games, 912 sessions, Gen 5, Tier 2 protects Gen 5 */
static void test_e2e_355_games_911_sessions_import_prx_consolidate(void) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Pre-import state: Gen 4 with 4 games, 10 sessions, 5 old journals */
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                          4, 10, 4, 1, "OLDG");
    helper_write_gen_manifests(db, 4);
    helper_write_journal(jr, "GHOST0001", 1, 90, 1699000000U);
    helper_write_journal(jr, "GHOST0002", 2, 120, 1699000500U);
    helper_write_journal(jr, "GHOST0003", 3, 180, 1699001000U);

    /* Transactional import of 355 games and 911 sessions */
    u32 target_gen = 0;
    ASSERT_EQ(db_tx_allocate_target_gen(db, &target_gen), DB_TX_OK);
    ASSERT_EQ(target_gen, 5U);

    ImportIntent intent;
    memset(&intent, 0, sizeof(intent));
    intent.target_gen_id = target_gen;
    ASSERT_EQ(db_tx_snapshot_preimport(db, &intent), DB_TX_OK);
    ASSERT_EQ(intent.has_preimport_backup, 1U);

    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp",
                          355, 911, target_gen, 1, "IMP");

    DbTxRecoveryInfo tx_info;
    ASSERT_EQ(db_tx_execute_staged_import(db, jr, &intent, &tx_info), DB_TX_OK);
    ASSERT_EQ(tx_info.generation_id, 5U);
    ASSERT_EQ(tx_info.games_count, 355U);
    ASSERT_EQ(tx_info.sessions_count, 911U);

    /* Pre-import journals & Gen 4 backups MUST be gone; Gen 5 backups & manifests active */
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/journals/jrn_GHOST0001.dat"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/journals/jrn_GHOST0002.dat"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/journals/jrn_GHOST0003.dat"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.gen_4.bak"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.gen_5.bak"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/sessions.gen_5.bak"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.intent"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    /* PRX Boot under total malloc OOM (Cave Story scenario!): MUST hit fast path Gen 5 */
    mock_set_fail_malloc(100);
    RecoveryResult rec;
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(rec.games_count, 355U);
    ASSERT_EQ(rec.sessions_count, 911U);

    /* Post-import journal for a new game + streaming consolidation (still under OOM!) */
    helper_write_journal(jr, "HBXF2817505", 10, 75, 1797000000U);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);

    ConsolidatorContext cctx;
    ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_OK);
    mock_set_fail_malloc(0);

    /* Verify ALL 355 imported games + 1 new game = 356 games, 911 + 1 = 912 sessions! */
    GameRegistryHeader final_hdr;
    u32 final_scrc = 0, final_scnt = 0;
    char rbuf[128];
    ASSERT_EQ(db_tx_validate_database_pair("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                                           "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                                           &final_hdr, &final_scrc, &final_scnt, rbuf, sizeof(rbuf)), DB_TX_OK);
    ASSERT_EQ(final_hdr.num_entries, 356U);
    ASSERT_EQ(final_scnt, 912U);
    ASSERT_EQ(final_hdr.reserved[0], 6U);

    /* Corrupt games.dat AFTER import: Tier 2 MUST restore Gen 5 (355 games), NEVER Gen 4 (4 games)! */
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/games.dat", "CORRUPT", 7);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_TIER2_RESTORE);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(rec.games_count, 355U);
    ASSERT_EQ(rec.sessions_count, 911U);
}

/* 3. Large Scale (1,000, 5,000, 10,000 games) + Sparse UIDs (1, 16384, 50000, 99999) + Overflow */
static void test_large_scale_and_sparse_uids_streaming(void) {
    const u32 counts[3] = { 1000U, 5000U, 10000U };
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    for (int i = 0; i < 3; ++i) {
        mock_vfs_reset();
        u32 n = counts[i];
        helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                              "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                              n, n, 0, 1, "BIG");
        /* Validate & adopt under OOM (zero malloc) */
        mock_set_fail_malloc(100);
        RecoveryResult rec;
        ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
        ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
        ASSERT_EQ(rec.games_count, n);
        ASSERT_EQ(rec.sessions_count, n);

        /* Consolidate 1 new session for game #n-1 (beyond 256!) */
        char last_id[16];
        snprintf(last_id, sizeof(last_id), "BIG%05u", (unsigned int)(n - 1U));
        helper_write_journal(jr, last_id, 99, 65, 1798000000U);
        ConsolidatorContext cctx;
        ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
        ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_OK);
        mock_set_fail_malloc(0);

        GameRegistryHeader hdr;
        u32 scrc = 0, scnt = 0;
        ASSERT_EQ(db_tx_validate_database_pair("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                                               "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                                               &hdr, &scrc, &scnt, NULL, 0), DB_TX_OK);
        ASSERT_EQ(hdr.num_entries, n);
        ASSERT_EQ(scnt, n + 1U);
    }

    /* Sparse UIDs spanning multiple 16384-bit windows (UIDs: 1, 16385, 32769, 49153, 65537, 81921, 98305) */
    mock_vfs_reset();
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                          7, 7, 0, 16384U, "SPR");
    GameRegistryHeader shdr;
    u32 sscrc = 0, sscnt = 0;
    ASSERT_EQ(db_tx_validate_database_pair("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                                           "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                                           &shdr, &sscrc, &sscnt, NULL, 0), DB_TX_OK);
    ASSERT_EQ(shdr.num_entries, 7U);
    ASSERT_EQ(sscnt, 7U);

    /* UINT32_MAX generation overflow rejection */
    mock_vfs_reset();
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                          1, 1, 0xFFFFFFFFU, 1, "OVF");
    u32 tgen = 0;
    ASSERT_EQ(db_tx_allocate_target_gen(db, &tgen), DB_TX_ERR_UNSUPPORTED_VER);
}

/* Helper to set up a committed import state with old DB (Gen 4) and new DB (Gen 5) */
static void setup_committed_import_fixture(const char *db, const char *jr, ImportIntent *out_commit) {
    mock_vfs_reset();
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                          4, 10, 4, 1, "OLD");
    helper_write_gen_manifests(db, 4);
    helper_write_journal(jr, "OLDJRN01", 1, 60, 1699000000U);

    memset(out_commit, 0, sizeof(*out_commit));
    out_commit->intent_magic = IMPORT_INTENT_MAGIC;
    out_commit->format_version = IMPORT_INTENT_VER;
    out_commit->intent_size = IMPORT_INTENT_SIZE;
    out_commit->tx_id = 0xCAFEBABEU;
    out_commit->target_gen_id = 5U;
    out_commit->creation_timestamp = 1700000000ULL;
    db_tx_snapshot_preimport(db, out_commit);

    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp",
                          12, 25, 5, 1, "NEW");
    db_tx_calc_file_crc("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp",
                        &out_commit->games_tmp_crc, &out_commit->games_tmp_size);
    db_tx_calc_file_crc("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp",
                        &out_commit->sessions_tmp_crc, &out_commit->sessions_tmp_size);

    u8 raw[64];
    out_commit->transaction_state = DB_TX_STATE_PREPARED;
    db_tx_import_intent_pack(out_commit, raw);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/import.intent", raw, 64);

    out_commit->transaction_state = DB_TX_STATE_COMMITTED;
    db_tx_import_intent_pack(out_commit, raw);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/import.commit", raw, 64);
}

/* 4. All 9 PROMOTING Mixed-Pair & Rollback Scenarios (P-1 through P-9) */
static void test_promoting_matrix_p1_to_p9(void) {
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";
    ImportIntent comm;
    RecoveryResult rec;

    /* P-1: games.dat=NEW, sessions.dat=OLD, sessions.import.tmp=NEW -> Roll-forward NEW */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(rec.games_count, 12U);
    ASSERT_EQ(rec.sessions_count, 25U);

    /* P-2: games.dat=OLD, sessions.dat=NEW, games.import.tmp=NEW -> Roll-forward NEW */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(rec.games_count, 12U);
    ASSERT_EQ(rec.sessions_count, 25U);

    /* P-3 & P-4: one .dat missing + .import.tmp intact -> Roll-forward NEW */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(rec.games_count, 12U);

    /* P-5: both .dat missing + both .import.tmp intact -> Roll-forward NEW */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(rec.games_count, 12U);

    /* P-6: Only 1 tmp valid (sessions.import.tmp corrupt) -> MUST NOT promote games.import.tmp; OLD preserved */
    setup_committed_import_fixture(db, jr, &comm);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", "BAD", 3);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 4U);
    ASSERT_EQ(rec.games_count, 4U);
    ASSERT_EQ(rec.sessions_count, 10U);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/journals/jrn_OLDJRN01.dat"));

    /* P-7: Both tmps missing + mixed .dat (games=NEW, sessions=missing) + *.preimport.bak intact -> Rollback OLD */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 4U);
    ASSERT_EQ(rec.games_count, 4U);
    ASSERT_EQ(rec.sessions_count, 10U);

    /* P-8: Partial preimport bak (sessions.preimport.bak missing, sessions.dat=OLD intact) -> Rollback OLD */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.preimport.bak");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 4U);
    ASSERT_EQ(rec.games_count, 4U);
    ASSERT_EQ(rec.sessions_count, 10U);

    /* P-9: No complete pair -> SAFE_DORMANT (RECOVERY_FAILED), zero artifact deletion! */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.preimport.bak");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), DB_TX_ERR_AMBIGUOUS);
    ASSERT_EQ(rec.status, RECOVERY_FAILED);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.preimport.bak"));
}

/* 5. BINDING_GENERATION (B1-B5), Finalization (F1-F5), Partial Rollback Cleanup,
 *    Commit Interruption, Intent Precedence & tracker_core SAFE_DORMANT Propagation */
static void test_binding_b1_b5_partial_rollback_and_safe_dormant(void) {
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";
    ImportIntent comm;
    RecoveryResult rec;

    /* B3 crash: backup.manifest removed mid-replacement while import.commit still present */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/backup.manifest");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/backup.manifest"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.manifest"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    /* Partial rollback cleanup: BOTH *.preimport.bak already removed, *.dat already match OLD CRCs,
     * import.intent removed (F4), crash before F5 (import.commit still present) -> MUST finalize cleanly, NOT SAFE_DORMANT! */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.preimport.bak");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.preimport.bak");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/import.intent");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rec.generation_id, 4U);
    ASSERT_EQ(rec.games_count, 4U);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    /* PREPARED truncated without import.commit -> ABORT, old DB preserved */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/import.commit");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/import.intent", "TRUNC", 5);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 4U);
    ASSERT_EQ(rec.games_count, 4U);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.intent"));

    /* Corrupt import.commit with untouched old DB -> ABORT safely */
    setup_committed_import_fixture(db, jr, &comm);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/import.commit", "CORRUPT_COMMIT", 14);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 4U);
    ASSERT_EQ(rec.games_count, 4U);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    /* Corrupt import.commit with modified .dat -> AMBIGUOUS -> SAFE_DORMANT + tracker_core_init_ex BLOCKED! */
    setup_committed_import_fixture(db, jr, &comm);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/import.commit", "CORRUPT_COMMIT", 14);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/games.dat", "MODIFIED", 8);
    TrackerCore core;
    int t_res = tracker_core_init(&core, db, jr);
    ASSERT_EQ(t_res, DB_TX_ERR_AMBIGUOUS);
    ASSERT_EQ(core.is_initialized, 0);
    ASSERT_EQ(core.is_game_active, 0);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    /* Pre-commit structural rejection: duplicate UIDs MUST fail before creating import.intent or import.commit */
    mock_vfs_reset();
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                          4, 10, 4, 1, "OLD");
    helper_write_gen_manifests(db, 4);
    ImportIntent bad_imp;
    memset(&bad_imp, 0, sizeof(bad_imp));
    bad_imp.target_gen_id = 5U;
    ASSERT_EQ(db_tx_snapshot_preimport(db, &bad_imp), DB_TX_OK);
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp",
                          2, 2, 5, 0, "DUP"); /* uid_stride=0 -> duplicate UID=1! */
    ASSERT_EQ(db_tx_execute_staged_import(db, jr, &bad_imp, NULL), DB_TX_ERR_CORRUPT);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.intent"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    /* Two simultaneous intents: import.commit (Priority 1) supersedes stale consolidation.intent */
    setup_committed_import_fixture(db, jr, &comm);
    ConsolidationIntent ci;
    memset(&ci, 0, sizeof(ci));
    ci.intent_magic = CONSOLIDATION_INTENT_MAGIC;
    ci.format_version = 1;
    ci.intent_size = CONSOLIDATION_INTENT_SIZE;
    ci.generation_id = 4;
    ci.target_gen_id = 5;
    ci.transaction_state = TX_STATE_COMMITTED;
    u8 craw[64];
    consolidation_intent_pack(&ci, craw);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent", craw, 64);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(rec.games_count, 12U);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent"));
}

/* 6. Consolidator >16 journals batch overflow, I/O error paths, and generation overflow */
static void test_consolidator_overflow_18_journals_and_io_errors(void) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";

    /* Stage 20 games and 18 distinct journals (exceeds CONSOLIDATOR_BATCH_IDS_MAX = 16) */
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                          20, 20, 1, 1, "OVJ");
    helper_write_gen_manifests(db, 1);

    for (u32 i = 0; i < 18U; ++i) {
        char did[16];
        snprintf(did, sizeof(did), "OVJ%05u", (unsigned int)i);
        helper_write_journal(jr, did, (u64)(i + 1U), 60U, 1799000000U + i * 100U);
    }
    /* Also add 1 brand-new game beyond batch 16 so new-entry append path is exercised */
    helper_write_journal(jr, "NEWGAME99", 99, 60U, 1799009900U);

    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 1);

    ConsolidatorContext cctx;
    ASSERT_EQ(journal_consolidator_init(&cctx, db, jr), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_OK);
    ASSERT_EQ(journal_consolidator_has_pending_work(db, jr), 0);

    GameRegistryHeader hdr;
    u32 scrc = 0, scnt = 0;
    ASSERT_EQ(db_tx_validate_database_pair("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                                           "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                                           &hdr, &scrc, &scnt, NULL, 0), DB_TX_OK);
    ASSERT_EQ(hdr.num_entries, 21U);
    ASSERT_EQ(scnt, 39U);

    /* Generation UINT32_MAX overflow in journal_consolidator_run */
    cctx.current_generation = 0xFFFFFFFFU;
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_ERR_UNSUPPORTED_VER);

    /* Write failure while preparing games.tmp placeholder (with no existing DB so skip=1 hits placeholder) */
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    cctx.current_generation = 2U;
    mock_set_fail_write_skip(1, 1); /* write 0 = space_check, write 1 = games.tmp placeholder */
    ASSERT_EQ(journal_consolidator_run(&cctx), GDIARY_ERR_IO);
    mock_set_fail_write_skip(0, 0);

    /* Write failure during streaming copy of existing games.dat -> games.tmp */
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                          20, 20, 2, 1, "OVJ");
    mock_set_fail_write_skip(7, 1); /* hits streaming copy chunk write */
    journal_consolidator_run(&cctx);
    mock_set_fail_write_skip(0, 0);
}

/* 7. Etapa 1: db_tx_abort_staging() safety guard */
static void test_abort_staging_guards_active_intents(void) {
    mock_vfs_reset();
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";

    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                          4, 10, 4, 1, "OLD");
    ImportIntent intent;
    memset(&intent, 0, sizeof(intent));
    intent.target_gen_id = 5U;
    ASSERT_EQ(db_tx_snapshot_preimport(db, &intent), DB_TX_OK);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "PARTIAL", 7);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", "PARTIAL", 7);

    /* Case A: No import.intent / import.commit -> safely removes all 4 staging/backup files, keeps *.dat */
    ASSERT_EQ(db_tx_abort_staging(db), DB_TX_OK);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.preimport.bak"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/sessions.preimport.bak"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.dat"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/sessions.dat"));

    /* Case B: import.intent exists -> MUST REFUSE to remove *.preimport.bak */
    ASSERT_EQ(db_tx_snapshot_preimport(db, &intent), DB_TX_OK);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/import.intent", "INTENT", 6);
    ASSERT_EQ(db_tx_abort_staging(db), DB_TX_ERR_AMBIGUOUS);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.preimport.bak"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/sessions.preimport.bak"));

    /* Case C: import.commit exists -> MUST REFUSE to remove *.preimport.bak */
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/import.intent");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/import.commit", "COMMIT", 6);
    ASSERT_EQ(db_tx_abort_staging(db), DB_TX_ERR_AMBIGUOUS);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.preimport.bak"));
}

/* 8. Etapa 3: Independent disk-persisted recovery tests for B1, B2, B4, and B5 */
static void test_binding_generation_b1_b2_b4_b5_individual(void) {
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";
    ImportIntent comm;
    RecoveryResult rec;
    GameRegistryHeader hdr;
    u32 scrc = 0, scnt = 0;

    /* B1: Crash while creating games.gen_5.bak.tmp (partial tmp left on disk, .dat already Gen 5) */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/games.gen_5.bak.tmp", "PARTIAL_BAK", 11);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(rec.games_count, 12U);
    ASSERT_EQ(rec.sessions_count, 25U);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.gen_5.bak"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/sessions.gen_5.bak"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    /* B2: Only games.gen_5.bak promoted, sessions.gen_5.bak missing/corrupt */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/sessions.gen_5.bak", "TRUNC_SBAK", 10);
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_EQ(db_tx_validate_database_pair("ms0:/PSP/COMMON/GameDiary/db/games.gen_5.bak",
                                           "ms0:/PSP/COMMON/GameDiary/db/sessions.gen_5.bak",
                                           &hdr, &scrc, &scnt, NULL, 0), DB_TX_OK);
    ASSERT_EQ(hdr.num_entries, 12U);
    ASSERT_EQ(scnt, 25U);

    /* B4: backup.manifest already Gen 5, consolidation.manifest missing */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    helper_write_gen_manifests(db, 5);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/consolidation.manifest");
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.manifest"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    /* B5: Both manifests already Gen 5, old games.gen_4.bak / sessions.gen_4.bak still present */
    setup_committed_import_fixture(db, jr, &comm);
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/games.dat");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    sceIoRename("ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", "ms0:/PSP/COMMON/GameDiary/db/sessions.dat");
    helper_write_gen_manifests(db, 5);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.gen_4.bak"));
    ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
    ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);
    ASSERT_EQ(rec.generation_id, 5U);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/games.gen_4.bak"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/sessions.gen_4.bak"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));
}

/* 9. Etapa 4: Dedicated tests for db_tx_reconcile_consolidation_intent() */
static void test_reconcile_consolidation_intent_all_cases(void) {
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    DbTxRecoveryInfo info;
    ConsolidationIntent ci;
    u8 craw[64];

    /* Case 1: Valid COMMITTED without import.commit + intact games.tmp & sessions.tmp -> roll-forward */
    mock_vfs_reset();
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat", 2, 2, 1, 1, "OLD");
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.tmp",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.tmp", 3, 5, 2, 1, "NEW");
    u32 gc = 0, gs = 0, sc = 0, ss = 0;
    db_tx_calc_file_crc("ms0:/PSP/COMMON/GameDiary/db/games.tmp", &gc, &gs);
    db_tx_calc_file_crc("ms0:/PSP/COMMON/GameDiary/db/sessions.tmp", &sc, &ss);
    memset(&ci, 0, sizeof(ci));
    ci.intent_magic = CONSOLIDATION_INTENT_MAGIC;
    ci.format_version = 1;
    ci.intent_size = CONSOLIDATION_INTENT_SIZE;
    ci.generation_id = 1;
    ci.target_gen_id = 2;
    ci.transaction_state = TX_STATE_COMMITTED;
    ci.games_tmp_crc = gc;
    ci.sessions_tmp_crc = sc;
    ci.games_tmp_size = gs;
    ci.sessions_tmp_size = ss;
    consolidation_intent_pack(&ci, craw);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent", craw, 64);

    ASSERT_EQ(db_tx_reconcile_consolidation_intent(db, &info), DB_TX_ROLLED_FORWARD);
    ASSERT_EQ(info.generation_id, 2U);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.manifest"));
    GameRegistryHeader hdr;
    u32 fscrc = 0, fscnt = 0;
    ASSERT_EQ(db_tx_validate_database_pair("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                                           "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                                           &hdr, &fscrc, &fscnt, NULL, 0), DB_TX_OK);
    ASSERT_EQ(hdr.num_entries, 3U);
    ASSERT_EQ(fscnt, 5U);

    /* Case 2: COMMITTED with one staging file missing -> aborts without mixing DB */
    mock_vfs_reset();
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat", 2, 2, 1, 1, "OLD");
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.tmp",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.tmp", 3, 5, 2, 1, "NEW");
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/db/sessions.tmp");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent", craw, 64);
    ASSERT_EQ(db_tx_reconcile_consolidation_intent(db, &info), DB_TX_ABORTED_OLD);
    ASSERT_EQ(db_tx_validate_database_pair("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                                           "ms0:/PSP/COMMON/GameDiary/db/sessions.dat",
                                           &hdr, &fscrc, &fscnt, NULL, 0), DB_TX_OK);
    ASSERT_EQ(hdr.num_entries, 2U);

    /* Case 3: Corrupt CRC in consolidation.intent -> safe abort */
    mock_vfs_reset();
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat", 2, 2, 1, 1, "OLD");
    craw[20] ^= 0xFFU;
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent", craw, 64);
    ASSERT_EQ(db_tx_reconcile_consolidation_intent(db, &info), DB_TX_ABORTED_OLD);
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent"));

    /* Case 4: I/O failure during roll-forward rename -> returns DB_TX_ERR_IO, then succeeds on retry */
    mock_vfs_reset();
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.dat", 2, 2, 1, 1, "OLD");
    helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.tmp",
                          "ms0:/PSP/COMMON/GameDiary/db/sessions.tmp", 3, 5, 2, 1, "NEW");
    consolidation_intent_pack(&ci, craw);
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent", craw, 64);
    mock_set_fail_rename(1);
    ASSERT_EQ(db_tx_reconcile_consolidation_intent(db, &info), DB_TX_ERR_IO);
    mock_set_fail_rename(0);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.intent"));
    /* Retry on next boot succeeds */
    ASSERT_EQ(db_tx_reconcile_consolidation_intent(db, &info), DB_TX_ROLLED_FORWARD);
    ASSERT_EQ(info.generation_id, 2U);
}

/* 10. Etapa 5: Direct fault injection (write / close / sync) inside db_tx_execute_staged_import() */
static void test_staged_import_fault_injection_write_close_sync(void) {
    const char *db = "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = "ms0:/PSP/COMMON/GameDiary/db/journals";
    RecoveryResult rec;

    /* Run 6 fault scenarios:
     * 0: fail write on import.intent (PREPARED)
     * 1: fail close on import.intent (PREPARED)
     * 2: fail sync after PREPARED
     * 3: fail write on import.commit (COMMITTED)
     * 4: fail close on import.commit (COMMITTED)
     * 5: fail sync after COMMITTED */
    for (int sc = 0; sc < 6; ++sc) {
        mock_vfs_reset();
        helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.dat",
                              "ms0:/PSP/COMMON/GameDiary/db/sessions.dat", 4, 10, 4, 1, "OLD");
        helper_write_gen_manifests(db, 4);

        ImportIntent intent;
        memset(&intent, 0, sizeof(intent));
        intent.target_gen_id = 5U;
        ASSERT_EQ(db_tx_snapshot_preimport(db, &intent), DB_TX_OK);
        helper_write_db_files("ms0:/PSP/COMMON/GameDiary/db/games.import.tmp",
                              "ms0:/PSP/COMMON/GameDiary/db/sessions.import.tmp", 12, 25, 5, 1, "NEW");

        if (sc == 0)      mock_set_fail_write(1);         /* import.intent write */
        else if (sc == 1) mock_set_fail_close_skip(4, 1); /* import.intent close (4 read closes precede it) */
        else if (sc == 2) mock_set_fail_sync_skip(1, 1);  /* sync 0 = staging, sync 1 = PREPARED */
        else if (sc == 3) mock_set_fail_write_skip(1, 1); /* write 0 = PREPARED, write 1 = COMMITTED */
        else if (sc == 4) mock_set_fail_close_skip(5, 1); /* import.commit close (5 closes precede it) */
        else if (sc == 5) mock_set_fail_sync_skip(2, 1);  /* sync 2 = COMMITTED */

        int res = db_tx_execute_staged_import(db, jr, &intent, NULL);
        mock_set_fail_write(0);
        mock_set_fail_write_skip(0, 0);
        mock_set_fail_close(0);
        mock_set_fail_sync(0);
        ASSERT_TRUE(res != DB_TX_OK);

        /* Discard all in-memory state and recover purely from disk */
        ASSERT_EQ(recovery_manager_check_and_recover(db, jr, &rec), GDIARY_OK);
        ASSERT_EQ(rec.status, RECOVERY_STABLE_GEN);

        /* Must be EITHER complete OLD (Gen 4: 4 games, 10 sessions) OR complete NEW (Gen 5: 12 games, 25 sessions) */
        int is_old = (rec.generation_id == 4U && rec.games_count == 4U && rec.sessions_count == 10U);
        int is_new = (rec.generation_id == 5U && rec.games_count == 12U && rec.sessions_count == 25U);
        ASSERT_TRUE(is_old || is_new);
    }
}

void run_import_persistence_tests(void) {
    RUN_TEST(test_import_intent_binary_layout_and_validation);
    RUN_TEST(test_e2e_355_games_911_sessions_import_prx_consolidate);
    RUN_TEST(test_large_scale_and_sparse_uids_streaming);
    RUN_TEST(test_promoting_matrix_p1_to_p9);
    RUN_TEST(test_binding_b1_b5_partial_rollback_and_safe_dormant);
    RUN_TEST(test_consolidator_overflow_18_journals_and_io_errors);
    RUN_TEST(test_abort_staging_guards_active_intents);
    RUN_TEST(test_binding_generation_b1_b2_b4_b5_individual);
    RUN_TEST(test_reconcile_consolidation_intent_all_cases);
    RUN_TEST(test_staged_import_fault_injection_write_close_sync);
}
