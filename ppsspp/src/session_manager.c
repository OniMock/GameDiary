/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Session & Run Identity Manager Implementation
 * -------------------------------------------------------------
 */

#include "session_manager.h"
#include <string.h>
#include <stdio.h>
#include <time.h>

/* Global variable in module BSS (captured by Save States) */
static u64 g_boot_run_id = 0;
/* Host anchor (intended to track actual running process) */
static u64 g_host_instance_id = 0;

static u64 generate_unique_seed(void) {
    u64 t = (u64)time(NULL);
    u64 tick = 0;
    sceRtcGetCurrentTick(&tick);
    return (t << 32) ^ tick ^ 0x5A5A5A5AA5A5A5A5ULL;
}

static int read_counter_file_valid(const char *file_path, SessionCounterBlock *out_block) {
    if (!file_path || !out_block) return 0;
    SceUID fd = sceIoOpen(file_path, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;
    u8 raw_block[32];
    int r = sceIoRead(fd, raw_block, 32);
    sceIoClose(fd);
    if (r == 32 && session_counter_unpack(raw_block, out_block) == GDIARY_OK) {
        return 1;
    }
    return 0;
}

static u64 scan_journals_max_session_id(const char *counter_path) {
    if (!counter_path) return 0;
    char jrn_dir[200];
    const char *slash = strrchr(counter_path, '/');
    if (slash) {
        size_t prefix_len = (size_t)(slash - counter_path);
        if (prefix_len + 10 >= sizeof(jrn_dir)) return 0;
        memcpy(jrn_dir, counter_path, prefix_len);
        jrn_dir[prefix_len] = '\0';
        strcat(jrn_dir, "/journals");
    } else {
        snprintf(jrn_dir, sizeof(jrn_dir), "ms0:/PSP/COMMON/GameDiary/db/journals");
    }

    SceUID dfd = sceIoDopen(jrn_dir);
    if (dfd < 0) return 0;

    u64 max_sid = 0;
    SceIoDirent dir;
    memset(&dir, 0, sizeof(dir));
    while (sceIoDread(dfd, &dir) > 0) {
        if (strncmp(dir.d_name, "jrn_", 4) == 0 && strstr(dir.d_name, ".dat") != NULL) {
            char full_path[512];
            snprintf(full_path, sizeof(full_path), "%s/%s", jrn_dir, dir.d_name);
            SceUID fd = sceIoOpen(full_path, PSP_O_RDONLY, 0777);
            if (fd >= 0) {
                u8 raw[64];
                while (sceIoRead(fd, raw, 64) == 64) {
                    JournalRecordV2 rec;
                    if (journal_record_v2_unpack(raw, &rec) == GDIARY_OK) {
                        u64 sid = rec.session_id & ~SESSION_DEGRADED_FLAG;
                        if (sid > max_sid) max_sid = sid;
                    }
                }
                sceIoClose(fd);
            }
        }
        memset(&dir, 0, sizeof(dir));
    }
    sceIoDclose(dfd);
    return max_sid;
}

static void extract_device_prefix(const char *path, char *out_dev, size_t out_sz);

static int commit_counter_with_backup(const char *path, const SessionCounterBlock *block) {
    if (!path || !block) return GDIARY_ERR_INVALID_ARG;

    u8 raw_block[32];
    session_counter_pack(block, raw_block);

    char tmp_path[168];
    char bak_path[168];
    char dev_prefix[32];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    snprintf(bak_path, sizeof(bak_path), "%s.bak", path);
    extract_device_prefix(path, dev_prefix, sizeof(dev_prefix));

    /* 1. Write and sync .tmp before touching original */
    SceUID wfd = sceIoOpen(tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (wfd < 0) return GDIARY_ERR_IO;
    int w = sceIoWrite(wfd, raw_block, 32);
    sceIoClose(wfd);
    if (w != 32) {
        sceIoRemove(tmp_path);
        return GDIARY_ERR_IO;
    }
    if (sceIoSync(dev_prefix, 0) < 0) {
        sceIoRemove(tmp_path);
        return GDIARY_ERR_IO;
    }

    /* 2. Distinguish absent original from real rename failure */
    SceUID pfd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    int orig_exists = (pfd >= 0);
    if (pfd >= 0) {
        sceIoClose(pfd);
    }

    int have_bak = 0;
    if (orig_exists) {
        sceIoRemove(bak_path);
        if (sceIoRename(path, bak_path) < 0) {
            /* Original exists and backup rename failed: do NOT overwrite original with .tmp */
            sceIoRemove(tmp_path);
            return GDIARY_ERR_IO;
        }
        have_bak = 1;
    }

    /* 3. Promote .tmp -> path; restore .bak if rename fails */
    if (sceIoRename(tmp_path, path) < 0) {
        if (have_bak) {
            sceIoRename(bak_path, path);
        }
        sceIoRemove(tmp_path);
        return GDIARY_ERR_IO;
    }

    /* 4. Remove .bak and sync; rename already succeeded on disk */
    if (have_bak) {
        sceIoRemove(bak_path);
    }
    sceIoSync(dev_prefix, 0);
    return GDIARY_OK;
}

void session_manager_simulate_save_state_restore(u64 restored_boot_run_id) {
    g_boot_run_id = restored_boot_run_id;
}

int session_manager_init(SessionContext *ctx, const char *counter_path) {
    if (!ctx) return GDIARY_ERR_INVALID_ARG;
    memset(ctx, 0, sizeof(SessionContext));

    const char *path = (counter_path && counter_path[0] != '\0') ?
                       counter_path : "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";

    strncpy(ctx->counter_path, path, sizeof(ctx->counter_path) - 1);
    ctx->counter_path[sizeof(ctx->counter_path) - 1] = '\0';

    g_host_instance_id = generate_unique_seed();
    g_boot_run_id = g_host_instance_id;

    ctx->host_instance_id = g_host_instance_id;
    ctx->boot_run_id = g_boot_run_id;

    SessionCounterBlock block;
    memset(&block, 0, sizeof(block));
    int counter_read_ok = read_counter_file_valid(path, &block);

    char bak_path[168];
    char tmp_path[168];
    snprintf(bak_path, sizeof(bak_path), "%s.bak", path);
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    /* Validate .dat, .bak and residual .tmp; never regress below highest known valid counter */
    u64 highest_known = counter_read_ok ? (block.global_session_seq & ~SESSION_DEGRADED_FLAG) : 0ULL;
    SessionCounterBlock alt_block;
    if (read_counter_file_valid(bak_path, &alt_block)) {
        u64 seq = alt_block.global_session_seq & ~SESSION_DEGRADED_FLAG;
        if (seq > highest_known) {
            highest_known = seq;
            if (!counter_read_ok) {
                block = alt_block;
                counter_read_ok = 1;
            }
        }
    }
    if (read_counter_file_valid(tmp_path, &alt_block)) {
        u64 seq = alt_block.global_session_seq & ~SESSION_DEGRADED_FLAG;
        if (seq > highest_known) {
            highest_known = seq;
            if (!counter_read_ok) {
                block = alt_block;
                counter_read_ok = 1;
            }
        }
    }

    /* Always scan journals so a valid-but-stale counter never reuses historical session IDs */
    u64 jrn_max = scan_journals_max_session_id(path);
    if (jrn_max > highest_known) {
        highest_known = jrn_max;
    }

    if (highest_known > 0) {
        block.magic = SESSION_COUNTER_MAGIC;
        block.version = 1;
        block.global_session_seq = highest_known + 1ULL;
    } else {
        block.magic = SESSION_COUNTER_MAGIC;
        block.version = 1;
        block.global_session_seq = 1;
    }
    block.last_boot_ts = (u64)time(NULL);
    u32 nonce = (u32)((g_host_instance_id >> 32) ^ g_host_instance_id ^ block.global_session_seq);
    if (nonce == 0) nonce = 1;
    block.reserved = nonce;

    int write_ok = (commit_counter_with_backup(path, &block) == GDIARY_OK);

    if (write_ok) {
        ctx->session_id = block.global_session_seq;
        ctx->run_nonce = nonce;
        ctx->is_degraded = 0;
    } else {
        /* Storage failure: generate degraded ephemeral session ID */
        ctx->session_id = block.global_session_seq | SESSION_DEGRADED_FLAG;
        ctx->run_nonce = 0;
        ctx->is_degraded = 1;
    }

    return GDIARY_OK;
}

int session_manager_check_inter_session_rollback(const SessionContext *ctx, u64 mem_session_id) {
    if (!ctx) return 0;
    /* If memory session ID is strictly less than current session ID, it came from an earlier boot */
    if (mem_session_id != 0 && mem_session_id < ctx->session_id) {
        return 1;
    }
    return 0;
}

int session_manager_is_restored_from_different_run(const SessionContext *ctx) {
    if (!ctx) return 0;
    /* In-memory check (supports unit test simulation) */
    if (g_boot_run_id != ctx->host_instance_id) {
        return 1;
    }
    /* Disk anchor check (survives PPSSPP Save State full-RAM/BSS restoration) */
    if (ctx->counter_path[0] != '\0' && !ctx->is_degraded) {
        SceUID fd = sceIoOpen(ctx->counter_path, PSP_O_RDONLY, 0777);
        if (fd >= 0) {
            u8 raw_block[32];
            int r = sceIoRead(fd, raw_block, 32);
            sceIoClose(fd);
            SessionCounterBlock disk_block;
            if (r == 32 && session_counter_unpack(raw_block, &disk_block) == GDIARY_OK) {
                if (disk_block.global_session_seq != ctx->session_id ||
                    (ctx->run_nonce != 0 && disk_block.reserved != ctx->run_nonce)) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

int session_manager_reconcile_restored_run(SessionContext *ctx) {
    if (!ctx) return GDIARY_ERR_INVALID_ARG;
    if (!session_manager_is_restored_from_different_run(ctx)) {
        return 0;
    }
    char path_copy[160];
    strncpy(path_copy, ctx->counter_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    int res = session_manager_init(ctx, path_copy);
    if (res != GDIARY_OK) {
        return res;
    }
    return 1;
}

int session_manager_next_session(SessionContext *ctx) {
    if (!ctx) return GDIARY_ERR_INVALID_ARG;

    const char *path = (ctx->counter_path[0] != '\0') ?
                       ctx->counter_path : "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";

    SessionCounterBlock block;
    memset(&block, 0, sizeof(block));
    int counter_read_ok = read_counter_file_valid(path, &block);
    if (!counter_read_ok) {
        char bak_path[168];
        snprintf(bak_path, sizeof(bak_path), "%s.bak", path);
        counter_read_ok = read_counter_file_valid(bak_path, &block);
    }

    u64 base_seq = (ctx->session_id & ~SESSION_DEGRADED_FLAG);
    if (counter_read_ok) {
        if (block.global_session_seq < base_seq) {
            block.global_session_seq = base_seq;
        }
        block.global_session_seq++;
    } else {
        block.magic = SESSION_COUNTER_MAGIC;
        block.version = 1;
        block.global_session_seq = base_seq + 1ULL;
    }
    block.last_boot_ts = (u64)time(NULL);
    /* Preserve existing boot run_nonce so B1 does not treat same-boot game switch as Load State */
    block.reserved = ctx->run_nonce;

    int write_ok = (commit_counter_with_backup(path, &block) == GDIARY_OK);

    if (write_ok) {
        ctx->session_id = block.global_session_seq;
        ctx->is_degraded = 0;
        return GDIARY_OK;
    }

    ctx->session_id = block.global_session_seq | SESSION_DEGRADED_FLAG;
    ctx->is_degraded = 1;
    return GDIARY_ERR_IO;
}

int session_manager_recover_counter(const char *counter_path, u64 highest_seen_id) {
    const char *path = (counter_path && counter_path[0] != '\0') ?
                       counter_path : "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";

    u64 max_known = highest_seen_id & ~SESSION_DEGRADED_FLAG;

    SessionCounterBlock existing;
    if (read_counter_file_valid(path, &existing)) {
        u64 seq = existing.global_session_seq & ~SESSION_DEGRADED_FLAG;
        if (seq > max_known) max_known = seq;
    }
    char bak_path[168], tmp_path[168];
    snprintf(bak_path, sizeof(bak_path), "%s.bak", path);
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (read_counter_file_valid(bak_path, &existing)) {
        u64 seq = existing.global_session_seq & ~SESSION_DEGRADED_FLAG;
        if (seq > max_known) max_known = seq;
    }
    if (read_counter_file_valid(tmp_path, &existing)) {
        u64 seq = existing.global_session_seq & ~SESSION_DEGRADED_FLAG;
        if (seq > max_known) max_known = seq;
    }
    u64 jrn_max = scan_journals_max_session_id(path);
    if (jrn_max > max_known) max_known = jrn_max;

    SessionCounterBlock block;
    memset(&block, 0, sizeof(block));
    block.magic = SESSION_COUNTER_MAGIC;
    block.version = 1;
    block.global_session_seq = max_known + 1ULL;
    block.last_boot_ts = (u64)time(NULL);
    block.reserved = 0;

    return commit_counter_with_backup(path, &block);
}

void runtime_marker_pack(const RuntimeMarker *src, u8 *out_36) {
    if (!src || !out_36) return;
    put_le32(&out_36[0], RUNTIME_MARKER_MAGIC);
    put_le32(&out_36[4], RUNTIME_MARKER_VERSION);
    put_le32(&out_36[8], src->run_nonce);
    put_le32(&out_36[12], src->reserved);
    put_le64(&out_36[16], src->runtime_tick_seq);
    put_le64(&out_36[24], src->session_id);
    u32 crc = journal_calc_crc32(out_36, 32);
    put_le32(&out_36[32], crc);
}

int runtime_marker_unpack(const u8 *in_36, size_t len, RuntimeMarker *dst) {
    if (!in_36 || !dst) return GDIARY_ERR_INVALID_ARG;
    if (len != RUNTIME_MARKER_SIZE) return GDIARY_ERR_CORRUPT;

    u32 magic = get_le32(&in_36[0]);
    u32 version = get_le32(&in_36[4]);
    if (magic != RUNTIME_MARKER_MAGIC || version != RUNTIME_MARKER_VERSION) {
        return GDIARY_ERR_CORRUPT;
    }

    u32 expected_crc = get_le32(&in_36[32]);
    u32 actual_crc = journal_calc_crc32(in_36, 32);
    if (expected_crc != actual_crc) {
        return GDIARY_ERR_CORRUPT;
    }

    dst->magic = magic;
    dst->version = version;
    dst->run_nonce = get_le32(&in_36[8]);
    dst->reserved = get_le32(&in_36[12]);
    dst->runtime_tick_seq = get_le64(&in_36[16]);
    dst->session_id = get_le64(&in_36[24]);
    dst->crc32 = expected_crc;
    return GDIARY_OK;
}

static void extract_device_prefix(const char *path, char *out_dev, size_t out_sz) {
    if (!out_dev || out_sz == 0) return;
    if (path) {
        const char *colon = strchr(path, ':');
        if (colon && (size_t)(colon - path + 1) < out_sz) {
            size_t len = (size_t)(colon - path + 1);
            memcpy(out_dev, path, len);
            out_dev[len] = '\0';
            return;
        }
    }
    strncpy(out_dev, "ms0:", out_sz - 1);
    out_dev[out_sz - 1] = '\0';
}

static int runtime_marker_read_file(const char *path, RuntimeMarker *out_marker) {
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return GDIARY_ERR_IO;

    u8 buf[RUNTIME_MARKER_SIZE + 4];
    int rd = sceIoRead(fd, buf, sizeof(buf));
    sceIoClose(fd);

    if (rd < 0) return GDIARY_ERR_IO;
    return runtime_marker_unpack(buf, (size_t)rd, out_marker);
}

int runtime_marker_read(const char *db_dir, RuntimeMarker *out_marker) {
    if (!db_dir || db_dir[0] == '\0' || !out_marker) return GDIARY_ERR_INVALID_ARG;
    memset(out_marker, 0, sizeof(RuntimeMarker));

    char mpath[280], tmp_path[296];
    snprintf(mpath, sizeof(mpath), "%s/runtime_marker.dat", db_dir);
    snprintf(tmp_path, sizeof(tmp_path), "%s/runtime_marker.dat.tmp", db_dir);

    RuntimeMarker main_m, tmp_m;
    int main_res = runtime_marker_read_file(mpath, &main_m);
    int tmp_res  = runtime_marker_read_file(tmp_path, &tmp_m);

    if (main_res == GDIARY_OK && tmp_res == GDIARY_OK) {
        /* Both valid: if same run_nonce, prefer higher monotonic sequence; otherwise prefer main */
        if (tmp_m.run_nonce == main_m.run_nonce && tmp_m.runtime_tick_seq > main_m.runtime_tick_seq) {
            *out_marker = tmp_m;
        } else {
            *out_marker = main_m;
        }
        return GDIARY_OK;
    }
    if (main_res == GDIARY_OK) {
        *out_marker = main_m;
        return GDIARY_OK;
    }
    if (tmp_res == GDIARY_OK) {
        /* Recovery when destination was removed before rename completed */
        *out_marker = tmp_m;
        return GDIARY_OK;
    }
    return (main_res == GDIARY_ERR_CORRUPT || tmp_res == GDIARY_ERR_CORRUPT)
           ? GDIARY_ERR_CORRUPT
           : GDIARY_ERR_IO;
}

int runtime_marker_write(const char *db_dir, const RuntimeMarker *marker) {
    if (!db_dir || db_dir[0] == '\0' || !marker) return GDIARY_ERR_INVALID_ARG;

    char mpath[280], tmp_path[296], dev[16];
    snprintf(mpath, sizeof(mpath), "%s/runtime_marker.dat", db_dir);
    snprintf(tmp_path, sizeof(tmp_path), "%s/runtime_marker.dat.tmp", db_dir);
    extract_device_prefix(db_dir, dev, sizeof(dev));

    u8 raw[RUNTIME_MARKER_SIZE];
    runtime_marker_pack(marker, raw);

    SceUID wfd = sceIoOpen(tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (wfd < 0) return GDIARY_ERR_IO;

    int wr = sceIoWrite(wfd, raw, RUNTIME_MARKER_SIZE);
    sceIoClose(wfd);
    if (wr != (int)RUNTIME_MARKER_SIZE) {
        sceIoRemove(tmp_path);
        return GDIARY_ERR_IO;
    }

    /* Sync staged temporary file BEFORE touching destination */
    if (sceIoSync(dev, 0) < 0) {
        return GDIARY_ERR_IO;
    }

    /* Try direct rename first; if destination exists and FS rejects overwrite, remove then rename */
    if (sceIoRename(tmp_path, mpath) < 0) {
        sceIoRemove(mpath);
        if (sceIoRename(tmp_path, mpath) < 0) {
            /* Keep tmp_path intact so runtime_marker_read() can still recover it */
            return GDIARY_ERR_IO;
        }
    }

    if (sceIoSync(dev, 0) < 0) {
        return GDIARY_ERR_IO;
    }
    return GDIARY_OK;
}
