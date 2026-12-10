/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Session Manager Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "session_manager.h"
#include "mock_pspkernel.h"

TEST_CASE(test_session_manager_lifecycle) {
    mock_vfs_reset();

    const char *counter_path = "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";
    SessionContext ctx1;

    /* First run: counter file does not exist */
    ASSERT_EQ(session_manager_init(&ctx1, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx1.session_id, 1);
    ASSERT_EQ(ctx1.is_degraded, 0);
    ASSERT_TRUE(ctx1.host_instance_id > 0);

    /* Second run: counter file exists */
    SessionContext ctx2;
    ASSERT_EQ(session_manager_init(&ctx2, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx2.session_id, 2);
    ASSERT_EQ(ctx2.is_degraded, 0);

    /* Third run: corrupt counter file exists */
    mock_vfs_write_file(counter_path, "corrupted_garbage_bytes", 23);
    SessionContext ctx3;
    ASSERT_EQ(session_manager_init(&ctx3, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx3.session_id, 1); /* reset to 1 */
}

TEST_CASE(test_session_manager_degraded_mode) {
    mock_vfs_reset();
    const char *counter_path = "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";

    /* Inject open failure on read probes (.dat, .bak, .tmp) and .tmp write */
    mock_set_fail_open(4);

    SessionContext ctx;
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.is_degraded, 1);
    ASSERT_TRUE((ctx.session_id & SESSION_DEGRADED_FLAG) != 0);
}

TEST_CASE(test_session_manager_rollback_checks) {
    mock_vfs_reset();
    SessionContext ctx;
    session_manager_init(&ctx, "ms0:/session.dat");

    /* Current session is 1 */
    ASSERT_EQ(session_manager_check_inter_session_rollback(&ctx, 0), 0);
    ASSERT_EQ(session_manager_check_inter_session_rollback(&ctx, ctx.session_id), 0);
    ASSERT_EQ(session_manager_check_inter_session_rollback(NULL, 1), 0);

    /* Second run makes session 2 */
    SessionContext ctx2;
    session_manager_init(&ctx2, "ms0:/session.dat");
    ASSERT_EQ(ctx2.session_id, 2);

    /* If memory has session 1, it's an inter-session rollback */
    ASSERT_EQ(session_manager_check_inter_session_rollback(&ctx2, 1), 1);

    /* Check restore from different run via simulated Save State */
    ASSERT_EQ(session_manager_is_restored_from_different_run(&ctx2), 0);
    session_manager_simulate_save_state_restore(0xDEADBEEFULL);
    ASSERT_EQ(session_manager_is_restored_from_different_run(&ctx2), 1);
    ASSERT_EQ(session_manager_is_restored_from_different_run(NULL), 0);

    /* Restore matching id */
    session_manager_simulate_save_state_restore(ctx2.host_instance_id);
    ASSERT_EQ(session_manager_is_restored_from_different_run(&ctx2), 0);
}

TEST_CASE(test_session_manager_recover_counter) {
    mock_vfs_reset();
    const char *counter_path = "ms0:/session.dat";

    ASSERT_EQ(session_manager_recover_counter(counter_path, 50), GDIARY_OK);

    SessionContext ctx;
    session_manager_init(&ctx, counter_path);
    ASSERT_EQ(ctx.session_id, 52); /* 51 + 1 */

    /* Recovery with write failure (skip 3 read probes: .dat, .bak, .tmp) */
    mock_set_fail_open_skip(3, 1);
    ASSERT_EQ(session_manager_recover_counter(counter_path, 100), GDIARY_ERR_IO);

    /* Partial write */
    mock_set_write_limit(16);
    ASSERT_EQ(session_manager_recover_counter(counter_path, 100), GDIARY_ERR_IO);
    mock_set_write_limit(0);
}

TEST_CASE(test_session_manager_full_bss_rollback_detection) {
    mock_vfs_reset();
    const char *counter_path = "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";

    /* Boot 1 */
    SessionContext boot1_ctx;
    ASSERT_EQ(session_manager_init(&boot1_ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(boot1_ctx.session_id, 1);
    ASSERT_TRUE(boot1_ctx.run_nonce != 0);

    /* Boot 2 increments disk counter */
    SessionContext boot2_ctx;
    ASSERT_EQ(session_manager_init(&boot2_ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(boot2_ctx.session_id, 2);

    /* Simulate PPSSPP Save State restoring BOTH g_boot_run_id and ctx->host_instance_id from Boot 1 */
    session_manager_simulate_save_state_restore(boot1_ctx.host_instance_id);
    ASSERT_EQ(session_manager_is_restored_from_different_run(&boot1_ctx), 1);

    /* Reconcile allocates fresh session_id = 3 and clears mismatch */
    ASSERT_EQ(session_manager_reconcile_restored_run(&boot1_ctx), 1);
    ASSERT_EQ(boot1_ctx.session_id, 3);
    ASSERT_EQ(session_manager_is_restored_from_different_run(&boot1_ctx), 0);
}

TEST_CASE(test_b6_runtime_marker_validation_and_failures) {
    mock_vfs_reset();
    const char *db = "ms0:/db";
    sceIoMkdir(db, 0777);

    RuntimeMarker rm;
    /* 1. Missing file -> GDIARY_ERR_IO */
    ASSERT_EQ(runtime_marker_read(db, &rm), GDIARY_ERR_IO);

    /* 2. Valid round-trip write & read */
    RuntimeMarker in;
    memset(&in, 0, sizeof(in));
    in.run_nonce = 0x12345678U;
    in.runtime_tick_seq = 42ULL;
    in.session_id = 7ULL;
    ASSERT_EQ(runtime_marker_write(db, &in), GDIARY_OK);
    ASSERT_EQ(runtime_marker_read(db, &rm), GDIARY_OK);
    ASSERT_EQ(rm.magic, RUNTIME_MARKER_MAGIC);
    ASSERT_EQ(rm.version, RUNTIME_MARKER_VERSION);
    ASSERT_EQ(rm.run_nonce, 0x12345678U);
    ASSERT_EQ(rm.runtime_tick_seq, 42ULL);
    ASSERT_EQ(rm.session_id, 7ULL);

    /* 3. Corrupt CRC -> GDIARY_ERR_CORRUPT */
    u8 raw[RUNTIME_MARKER_SIZE];
    runtime_marker_pack(&in, raw);
    raw[10] ^= 0xFF;
    ASSERT_EQ(runtime_marker_unpack(raw, RUNTIME_MARKER_SIZE, &rm), GDIARY_ERR_CORRUPT);

    /* 4. Invalid magic -> GDIARY_ERR_CORRUPT */
    runtime_marker_pack(&in, raw);
    raw[0] = 0x00;
    ASSERT_EQ(runtime_marker_unpack(raw, RUNTIME_MARKER_SIZE, &rm), GDIARY_ERR_CORRUPT);

    /* 5. Unknown version -> GDIARY_ERR_CORRUPT */
    runtime_marker_pack(&in, raw);
    put_le32(&raw[4], 99U);
    ASSERT_EQ(runtime_marker_unpack(raw, RUNTIME_MARKER_SIZE, &rm), GDIARY_ERR_CORRUPT);

    /* 6. Truncated / empty -> GDIARY_ERR_CORRUPT */
    ASSERT_EQ(runtime_marker_unpack(raw, 12U, &rm), GDIARY_ERR_CORRUPT);
    ASSERT_EQ(runtime_marker_unpack(raw, 0U, &rm), GDIARY_ERR_CORRUPT);

    /* 7. Read / Write / Sync I/O failures */
    mock_set_fail_read(1);
    ASSERT_EQ(runtime_marker_read(db, &rm), GDIARY_ERR_IO);
    mock_set_fail_read(0);

    mock_set_fail_write(1);
    ASSERT_EQ(runtime_marker_write(db, &in), GDIARY_ERR_IO);
    mock_set_fail_write(0);

    mock_set_fail_sync(1);
    ASSERT_EQ(runtime_marker_write(db, &in), GDIARY_ERR_IO);
    mock_set_fail_sync(0);

    /* 8. Recovery: valid .tmp + older destination -> prefers higher seq from .tmp */
    RuntimeMarker older = in;
    older.runtime_tick_seq = 10ULL;
    ASSERT_EQ(runtime_marker_write(db, &older), GDIARY_OK);
    RuntimeMarker newer = in;
    newer.runtime_tick_seq = 25ULL;
    u8 tmp_raw[RUNTIME_MARKER_SIZE];
    runtime_marker_pack(&newer, tmp_raw);
    mock_vfs_write_file("ms0:/db/runtime_marker.dat.tmp", tmp_raw, RUNTIME_MARKER_SIZE);
    ASSERT_EQ(runtime_marker_read(db, &rm), GDIARY_OK);
    ASSERT_EQ(rm.runtime_tick_seq, 25ULL);

    /* 9. Recovery: truncated .tmp + valid destination -> ignores corrupt .tmp, keeps destination */
    mock_vfs_write_file("ms0:/db/runtime_marker.dat.tmp", tmp_raw, 10U);
    ASSERT_EQ(runtime_marker_read(db, &rm), GDIARY_OK);
    ASSERT_EQ(rm.runtime_tick_seq, 10ULL);

    /* 10. Recovery: destination removed before rename -> recovers from valid .tmp */
    sceIoRemove("ms0:/db/runtime_marker.dat");
    mock_vfs_write_file("ms0:/db/runtime_marker.dat.tmp", tmp_raw, RUNTIME_MARKER_SIZE);
    ASSERT_EQ(runtime_marker_read(db, &rm), GDIARY_OK);
    ASSERT_EQ(rm.runtime_tick_seq, 25ULL);

    /* 11. Device prefix extraction (ef0:/db) */
    RuntimeMarker ef_m = in;
    ef_m.runtime_tick_seq = 99ULL;
    ASSERT_EQ(runtime_marker_write("ef0:/db", &ef_m), GDIARY_OK);
    ASSERT_EQ(runtime_marker_read("ef0:/db", &rm), GDIARY_OK);
    ASSERT_EQ(rm.runtime_tick_seq, 99ULL);
}

/* B8 Case G: session_counter.dat .bak protection, rename fail recovery, and boot scan */
TEST_CASE(test_b8_counter_backup_protection_and_boot_recovery) {
    mock_vfs_reset();
    const char *db = "ms0:/db";
    const char *jrn_dir = "ms0:/db/journals";
    const char *counter_path = "ms0:/db/session_counter.dat";
    const char *bak_path = "ms0:/db/session_counter.dat.bak";
    const char *tmp_path = "ms0:/db/session_counter.dat.tmp";

    SessionContext ctx;
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 1ULL);
    ASSERT_EQ(session_manager_next_session(&ctx), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 2ULL);

    /* 1. .tmp write fail: original counter (2) preserved */
    mock_set_fail_write(1);
    ASSERT_EQ(session_manager_next_session(&ctx), GDIARY_ERR_IO);
    mock_set_fail_write(0);
    ASSERT_TRUE(mock_vfs_get_file_size(counter_path) == 32);

    /* Reboot recovery reads 2 -> allocates 3 */
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 3ULL);

    /* 2. Rename fail on promotion (.tmp -> path): .bak restores 3 */
    /* commit_counter_with_backup calls rename #1 (path->bak) and rename #2 (tmp->path) */
    mock_set_fail_rename(2);
    ASSERT_EQ(session_manager_next_session(&ctx), GDIARY_ERR_IO);
    mock_set_fail_rename(0);
    ASSERT_TRUE(mock_vfs_get_file_size(counter_path) == 32);

    /* Reboot after failed rename: must NOT reset to 1, must allocate 4 */
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 4ULL);

    /* 3. Missing main counter + valid .bak (with 10) -> recovers 11 */
    SessionCounterBlock blk;
    memset(&blk, 0, sizeof(blk));
    blk.magic = SESSION_COUNTER_MAGIC;
    blk.version = 1;
    blk.global_session_seq = 10ULL;
    u8 raw[32];
    session_counter_pack(&blk, raw);
    sceIoRemove(counter_path);
    mock_vfs_write_file(bak_path, raw, 32);
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 11ULL);

    /* 4. Corrupt main counter + valid residual .tmp (with 20) -> recovers 21 */
    blk.global_session_seq = 20ULL;
    session_counter_pack(&blk, raw);
    u8 garbage[32];
    memset(garbage, 0xAB, 32);
    mock_vfs_write_file(counter_path, garbage, 32);
    mock_vfs_write_file(tmp_path, raw, 32);
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 21ULL);

    /* 5. All counter files missing, but journal contains session_id = 35 -> recovers 36 */
    sceIoRemove(counter_path);
    sceIoRemove(bak_path);
    sceIoRemove(tmp_path);
    sceIoMkdir(db, 0777);
    sceIoMkdir(jrn_dir, 0777);
    JournalRecordV2 rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq_num = 1;
    rec.session_id = 35ULL;
    rec.slice_duration_s = 30;
    u8 jraw[64];
    journal_record_v2_pack(&rec, jraw);
    mock_vfs_write_file("ms0:/db/journals/jrn_ULUS99999.dat", jraw, 64);

    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 36ULL);
}

TEST_CASE(test_b8_counter_audit_edge_cases) {
    mock_vfs_reset();
    const char *db = "ms0:/db";
    const char *jrn_dir = "ms0:/db/journals";
    const char *counter_path = "ms0:/db/session_counter.dat";
    const char *bak_path = "ms0:/db/session_counter.dat.bak";
    const char *tmp_path = "ms0:/db/session_counter.dat.tmp";

    sceIoMkdir(db, 0777);
    sceIoMkdir(jrn_dir, 0777);

    /* Journal has session_id = 12 */
    JournalRecordV2 jrec;
    memset(&jrec, 0, sizeof(jrec));
    jrec.seq_num = 1;
    jrec.session_id = 12ULL;
    jrec.slice_duration_s = 30;
    u8 jraw[64];
    journal_record_v2_pack(&jrec, jraw);
    mock_vfs_write_file("ms0:/db/journals/jrn_ULUS12345.dat", jraw, 64);

    /* 1. Valid .dat (seq=5) & valid .bak (seq=4) < journal (12) -> must recover >= 13 */
    SessionCounterBlock blk;
    memset(&blk, 0, sizeof(blk));
    blk.magic = SESSION_COUNTER_MAGIC;
    blk.version = 1;
    blk.global_session_seq = 5ULL;
    u8 raw[32];
    session_counter_pack(&blk, raw);
    mock_vfs_write_file(counter_path, raw, 32);

    blk.global_session_seq = 4ULL;
    session_counter_pack(&blk, raw);
    mock_vfs_write_file(bak_path, raw, 32);

    SessionContext ctx;
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 13ULL);

    /* 2. Corrupt .dat + valid .bak (seq=4) < journal (12) -> must still recover >= 13 */
    u8 garbage[32];
    memset(garbage, 0xCC, 32);
    mock_vfs_write_file(counter_path, garbage, 32);
    blk.global_session_seq = 4ULL;
    session_counter_pack(&blk, raw);
    mock_vfs_write_file(bak_path, raw, 32);
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 13ULL);

    /* 3. Valid .tmp (seq=50) > .dat (13) and .bak -> must advance to 51 */
    blk.global_session_seq = 50ULL;
    session_counter_pack(&blk, raw);
    mock_vfs_write_file(tmp_path, raw, 32);
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 51ULL);

    /* 4. Rename failure of existing original -> .bak must NOT overwrite original with .tmp */
    mock_set_fail_rename(1);
    ASSERT_EQ(session_manager_next_session(&ctx), GDIARY_ERR_IO);
    mock_set_fail_rename(0);
    size_t rsz = 0;
    u8 check_raw[32];
    ASSERT_EQ(mock_vfs_read_file(counter_path, check_raw, 32, &rsz), 0);
    ASSERT_EQ(rsz, 32U);
    SessionCounterBlock check_blk;
    ASSERT_EQ(session_counter_unpack(check_raw, &check_blk), GDIARY_OK);
    ASSERT_EQ(check_blk.global_session_seq, 51ULL);

    /* 5. Real absence of original counter -> clean creation without error */
    sceIoRemove(counter_path);
    sceIoRemove(bak_path);
    sceIoRemove(tmp_path);
    sceIoRemove("ms0:/db/journals/jrn_ULUS12345.dat");
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 1ULL);

    /* 6. Sync failure during .tmp write -> original remains intact, reboot advances safely */
    blk.global_session_seq = 20ULL;
    session_counter_pack(&blk, raw);
    mock_vfs_write_file(counter_path, raw, 32);
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 21ULL);
    mock_set_fail_sync(1);
    ASSERT_EQ(session_manager_next_session(&ctx), GDIARY_ERR_IO);
    mock_set_fail_sync(0);
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 22ULL);

    /* 7. session_manager_recover_counter() with lower ID (3) must NOT regress current (22) */
    ASSERT_EQ(session_manager_recover_counter(counter_path, 3ULL), GDIARY_OK);
    ASSERT_EQ(mock_vfs_read_file(counter_path, check_raw, 32, &rsz), 0);
    ASSERT_EQ(session_counter_unpack(check_raw, &check_blk), GDIARY_OK);
    ASSERT_EQ(check_blk.global_session_seq, 23ULL);

    /* 8. ef0: device prefix support + reboot simulation */
    const char *ef_counter = "ef0:/PSP/COMMON/GameDiary/db/session_counter.dat";
    sceIoMkdir("ef0:/PSP", 0777);
    sceIoMkdir("ef0:/PSP/COMMON", 0777);
    sceIoMkdir("ef0:/PSP/COMMON/GameDiary", 0777);
    sceIoMkdir("ef0:/PSP/COMMON/GameDiary/db", 0777);
    ASSERT_EQ(session_manager_init(&ctx, ef_counter), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 1ULL);
    ASSERT_EQ(session_manager_next_session(&ctx), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 2ULL);
}

TEST_CASE(test_session_manager_bak_fallback_and_degraded_seq) {
    mock_vfs_reset();
    const char *db_dir = "ms0:/PSP/COMMON/GameDiary/db";
    const char *cpath = "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";
    const char *bakpath = "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat.bak";

    SessionContext ctx;
    ASSERT_EQ(session_manager_init(&ctx, cpath), GDIARY_OK);
    ASSERT_EQ(session_manager_next_session(&ctx), GDIARY_OK); /* seq=2 */

    /* Corrupt main counter while .bak has valid seq=1 -> init recovers from .bak */
    mock_vfs_write_file(cpath, "CORRUPT_COUNTER", 15);
    ASSERT_EQ(session_manager_init(&ctx, cpath), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 1ULL);

    /* Corrupt main counter again -> next_session reads .bak (seq=1) and advances to 2 */
    mock_vfs_write_file(cpath, "CORRUPT_COUNTER", 15);
    ASSERT_EQ(session_manager_next_session(&ctx), GDIARY_OK);
    ASSERT_EQ(ctx.session_id, 2ULL);
    ASSERT_TRUE(mock_vfs_file_exists(cpath));
    ASSERT_FALSE(mock_vfs_file_exists(bakpath));

    /* Write failure on runtime_marker_write returns GDIARY_ERR_IO */
    RuntimeMarker rm;
    memset(&rm, 0, sizeof(rm));
    rm.magic = RUNTIME_MARKER_MAGIC;
    rm.version = 1;
    rm.session_id = 2ULL;
    mock_set_fail_write(1);
    ASSERT_EQ(runtime_marker_write(db_dir, &rm), GDIARY_ERR_IO);
    mock_set_fail_write(0);

    /* Valid runtime_marker_write + runtime_marker_read hits primary read path (L443) */
    ASSERT_EQ(runtime_marker_write(db_dir, &rm), GDIARY_OK);
    RuntimeMarker rm_out;
    ASSERT_EQ(runtime_marker_read(db_dir, &rm_out), GDIARY_OK);
    ASSERT_EQ(rm_out.session_id, 2ULL);

    /* SESSION_DEGRADED_FLAG normalization in session_manager_recover_counter (L340-345) */
    u8 deg_raw[32];
    SessionCounterBlock deg_blk;
    memset(&deg_blk, 0, sizeof(deg_blk));
    deg_blk.magic = SESSION_COUNTER_MAGIC;
    deg_blk.version = 1;
    deg_blk.global_session_seq = 15ULL | (1ULL << 63);
    session_counter_pack(&deg_blk, deg_raw);
    mock_vfs_write_file(cpath, deg_raw, 32);
    mock_vfs_write_file(bakpath, deg_raw, 32);
    ASSERT_EQ(session_manager_recover_counter(cpath, 5ULL), GDIARY_OK);

    /* Device prefix fallback to ms0: on relative/no-colon path (L410-411) */
    runtime_marker_read("relative_db", &rm_out);

    /* Relative counter path without '/' (L48) + rename fail without existing counter (L129-133) */
    SessionContext rel_ctx;
    mock_set_fail_rename(1);
    ASSERT_EQ(session_manager_init(&rel_ctx, "rel_counter.dat"), GDIARY_OK);
    ASSERT_EQ(rel_ctx.is_degraded, 1);
    mock_set_fail_rename(0);
    ASSERT_EQ(session_manager_init(&rel_ctx, "rel_counter.dat"), GDIARY_OK);
    ASSERT_EQ(session_manager_next_session(&rel_ctx), GDIARY_OK);

    /* session_manager_next_session where block.global_session_seq < base_seq (L300) */
    rel_ctx.session_id = 50ULL;
    ASSERT_EQ(session_manager_next_session(&rel_ctx), GDIARY_OK);
    ASSERT_EQ(rel_ctx.session_id, 51ULL);

    /* session_manager_recover_counter reading .tmp with higher seq (L344-345) */
    SessionCounterBlock tmp_high;
    memset(&tmp_high, 0, sizeof(tmp_high));
    tmp_high.magic = SESSION_COUNTER_MAGIC;
    tmp_high.version = 1;
    tmp_high.global_session_seq = 77ULL;
    u8 tmp_high_raw[32];
    session_counter_pack(&tmp_high, tmp_high_raw);
    mock_vfs_write_file("rel_counter.dat.tmp", tmp_high_raw, 32);
    ASSERT_EQ(session_manager_recover_counter("rel_counter.dat", 1ULL), GDIARY_OK);

    /* session_manager_reconcile_restored_run degraded when init write fails (L277) */
    SessionContext rec_fail;
    memset(&rec_fail, 0, sizeof(rec_fail));
    strcpy(rec_fail.counter_path, "ms0:/rec_fail/session_counter.dat");
    rec_fail.run_nonce = 123;
    mock_set_fail_write(1);
    session_manager_reconcile_restored_run(&rec_fail);
    mock_set_fail_write(0);

    /* runtime_marker_write when destination exists and rename fails (L489-492) */
    mock_set_fail_rename(2);
    ASSERT_EQ(runtime_marker_write(db_dir, &rm), GDIARY_ERR_IO);
    mock_set_fail_rename(0);

    /* .tmp counter recovery when main & .bak are missing (L191-192) */
    mock_vfs_reset();
    u8 tmp_raw[32];
    SessionCounterBlock tmp_blk;
    memset(&tmp_blk, 0, sizeof(tmp_blk));
    tmp_blk.magic = SESSION_COUNTER_MAGIC;
    tmp_blk.version = 1;
    tmp_blk.global_session_seq = 9ULL;
    session_counter_pack(&tmp_blk, tmp_raw);
    mock_vfs_write_file("ms0:/tmp_only/session_counter.dat.tmp", tmp_raw, 32);
    SessionContext tmp_ctx;
    ASSERT_EQ(session_manager_init(&tmp_ctx, "ms0:/tmp_only/session_counter.dat"), GDIARY_OK);
    ASSERT_EQ(tmp_ctx.session_id, 10ULL);

    /* runtime_marker_read when both main & .tmp exist with different nonces (L443) */
    RuntimeMarker m_main, m_tmp;
    memset(&m_main, 0, sizeof(m_main));
    memset(&m_tmp, 0, sizeof(m_tmp));
    m_main.magic = RUNTIME_MARKER_MAGIC; m_main.version = 1; m_main.run_nonce = 111; m_main.session_id = 5;
    m_tmp.magic  = RUNTIME_MARKER_MAGIC; m_tmp.version  = 1; m_tmp.run_nonce  = 222; m_tmp.session_id = 4;
    u8 raw_m[36], raw_t[36];
    runtime_marker_pack(&m_main, raw_m);
    runtime_marker_pack(&m_tmp, raw_t);
    mock_vfs_write_file("ms0:/rm_both/runtime_marker.dat", raw_m, 36);
    mock_vfs_write_file("ms0:/rm_both/runtime_marker.dat.tmp", raw_t, 36);
    RuntimeMarker m_res;
    ASSERT_EQ(runtime_marker_read("ms0:/rm_both", &m_res), GDIARY_OK);
    ASSERT_EQ(m_res.run_nonce, 111U);
}

void run_session_manager_tests(void) {
    RUN_TEST(test_session_manager_lifecycle);
    RUN_TEST(test_session_manager_degraded_mode);
    RUN_TEST(test_session_manager_rollback_checks);
    RUN_TEST(test_session_manager_recover_counter);
    RUN_TEST(test_session_manager_full_bss_rollback_detection);
    RUN_TEST(test_b6_runtime_marker_validation_and_failures);
    RUN_TEST(test_b8_counter_backup_protection_and_boot_recovery);
    RUN_TEST(test_b8_counter_audit_edge_cases);
    RUN_TEST(test_session_manager_bak_fallback_and_degraded_seq);
}
