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

void session_manager_simulate_save_state_restore(u64 restored_boot_run_id) {
    g_boot_run_id = restored_boot_run_id;
}

int session_manager_init(SessionContext *ctx, const char *counter_path) {
    if (!ctx) return GDIARY_ERR_INVALID_ARG;
    memset(ctx, 0, sizeof(SessionContext));

    const char *path = (counter_path && counter_path[0] != '\0') ?
                       counter_path : "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";

    g_host_instance_id = generate_unique_seed();
    g_boot_run_id = g_host_instance_id;

    ctx->host_instance_id = g_host_instance_id;
    ctx->boot_run_id = g_boot_run_id;

    SessionCounterBlock block;
    memset(&block, 0, sizeof(block));
    u8 raw_block[32];
    int counter_read_ok = 0;

    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        int r = sceIoRead(fd, raw_block, 32);
        sceIoClose(fd);
        if (r == 32 && session_counter_unpack(raw_block, &block) == GDIARY_OK) {
            counter_read_ok = 1;
        }
    }

    if (counter_read_ok) {
        block.global_session_seq++;
    } else {
        block.magic = SESSION_COUNTER_MAGIC;
        block.version = 1;
        block.global_session_seq = 1;
        block.reserved = 0;
    }
    block.last_boot_ts = (u64)time(NULL);

    /* Stage and promote session_counter.tmp */
    char tmp_path[160];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    session_counter_pack(&block, raw_block);

    int write_ok = 0;
    SceUID wfd = sceIoOpen(tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (wfd >= 0) {
        int w = sceIoWrite(wfd, raw_block, 32);
        sceIoClose(wfd);
        if (w == 32) {
            sceIoRemove(path);
            if (sceIoRename(tmp_path, path) >= 0) {
                sceIoSync("ms0:", 0);
                write_ok = 1;
            }
        }
    }

    if (write_ok) {
        ctx->session_id = block.global_session_seq;
        ctx->is_degraded = 0;
    } else {
        /* Storage failure: generate degraded ephemeral session ID */
        ctx->session_id = block.global_session_seq | SESSION_DEGRADED_FLAG;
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
    /* If g_boot_run_id was reverted by Load State from another run, it won't match g_host_instance_id */
    if (g_boot_run_id != ctx->host_instance_id) {
        return 1;
    }
    return 0;
}

int session_manager_recover_counter(const char *counter_path, u64 highest_seen_id) {
    const char *path = (counter_path && counter_path[0] != '\0') ?
                       counter_path : "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";

    SessionCounterBlock block;
    memset(&block, 0, sizeof(block));
    block.magic = SESSION_COUNTER_MAGIC;
    block.version = 1;
    block.global_session_seq = highest_seen_id + 1;
    block.last_boot_ts = (u64)time(NULL);
    block.reserved = 0;

    u8 raw_block[32];
    session_counter_pack(&block, raw_block);

    char tmp_path[160];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    SceUID wfd = sceIoOpen(tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (wfd < 0) return GDIARY_ERR_IO;
    int w = sceIoWrite(wfd, raw_block, 32);
    sceIoClose(wfd);
    if (w != 32) {
        sceIoRemove(tmp_path);
        return GDIARY_ERR_IO;
    }
    sceIoRemove(path);
    if (sceIoRename(tmp_path, path) < 0) return GDIARY_ERR_IO;
    sceIoSync("ms0:", 0);
    return GDIARY_OK;
}
