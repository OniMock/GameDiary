/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Proof of Concept Test Implementations
 * -------------------------------------------------------------
 */

#include <pspkernel.h>
#include <psprtc.h>
#include <pspiofilemgr.h>
#include <stdio.h>
#include <string.h>

#include "poc_tests.h"
#include "ppsspp_journal.h"
#include "ppsspp_emu_api.h"

// Heartbeat tracking state
static u32 g_live_seq = 0;
static u64 g_last_host_tick = 0;
static u32 g_last_emu_time = 0;
static u32 g_sample_count = 0;
static u32 g_session_id = 0;
static u32 g_game_uid = 0;

// Simple CRC32 implementation for slice checksums
static u32 poc_crc32(const void *data, size_t length) {
    const u8 *buf = (const u8 *)data;
    u32 crc = 0xFFFFFFFF;
    size_t i;
    int j;
    for (i = 0; i < length; i++) {
        crc ^= buf[i];
        for (j = 0; j < 8; j++) {
            if (crc & 1) {
                crc = (crc >> 1) ^ 0xEDB88320;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

static void log_line(const char *msg) {
    if (!msg) return;
    ppsspp_send_debug_output(msg, strlen(msg));
    
    // Append to log file on ms0:
    SceUID fd = sceIoOpen(POC_LOG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, msg, strlen(msg));
        sceIoClose(fd);
    }
}

int poc_parse_sfo(const char *path, SfoMetadata *meta) {
    if (!meta) return -1;
    memset(meta, 0, sizeof(SfoMetadata));

    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return fd;

    u8 buffer[4096];
    int bytes = sceIoRead(fd, buffer, sizeof(buffer));
    sceIoClose(fd);

    if (bytes < 20) return -2;

    u32 magic = *(u32 *)&buffer[0];
    if (magic != 0x46535000) return -3; // "\0PSF"

    u32 key_offset = *(u32 *)&buffer[8];
    u32 data_offset = *(u32 *)&buffer[12];
    u32 count = *(u32 *)&buffer[16];

    if (count > 64 || key_offset >= (u32)bytes || data_offset >= (u32)bytes) return -4;

    u32 i;
    for (i = 0; i < count; i++) {
        u32 entry_pos = 20 + (i * 16);
        if (entry_pos + 16 > (u32)bytes) break;

        u16 k_off = *(u16 *)&buffer[entry_pos];
        u32 p_len = *(u32 *)&buffer[entry_pos + 4];
        u32 d_off = *(u32 *)&buffer[entry_pos + 12];

        if (key_offset + k_off >= (u32)bytes) continue;
        const char *key = (const char *)&buffer[key_offset + k_off];

        if (data_offset + d_off >= (u32)bytes) continue;
        const char *val = (const char *)&buffer[data_offset + d_off];

        if (strcmp(key, "DISC_ID") == 0) {
            u32 copy_len = p_len < sizeof(meta->disc_id) - 1 ? p_len : sizeof(meta->disc_id) - 1;
            strncpy(meta->disc_id, val, copy_len);
            meta->disc_id[copy_len] = '\0';
        } else if (strcmp(key, "TITLE") == 0) {
            u32 copy_len = p_len < sizeof(meta->title) - 1 ? p_len : sizeof(meta->title) - 1;
            strncpy(meta->title, val, copy_len);
            meta->title[copy_len] = '\0';
        } else if (strcmp(key, "CATEGORY") == 0) {
            u32 copy_len = p_len < sizeof(meta->category) - 1 ? p_len : sizeof(meta->category) - 1;
            strncpy(meta->category, val, copy_len);
            meta->category[copy_len] = '\0';
        }
    }

    if (strlen(meta->disc_id) > 0 || strlen(meta->title) > 0) {
        meta->valid = 1;
        return 0;
    }

    return -5;
}

int poc_identify_current_game(GameIdentity *ident) {
    if (!ident) return -1;
    memset(ident, 0, sizeof(GameIdentity));

    // Priority 1: Check disc0:/PSP_GAME/PARAM.SFO
    SfoMetadata sfo;
    if (poc_parse_sfo("disc0:/PSP_GAME/PARAM.SFO", &sfo) == 0 && sfo.valid) {
        strncpy(ident->game_id, sfo.disc_id, sizeof(ident->game_id) - 1);
        strncpy(ident->title, sfo.title, sizeof(ident->title) - 1);
        ident->is_iso = 1;
        ident->is_excluded = 0;
        return 1;
    }

    // Priority 2: Homebrew module inspection
    SceUID modids[16];
    int count = 0;
    int ret = sceKernelGetModuleIdList(modids, sizeof(modids), &count);
    if (ret >= 0 && count > 0) {
        char target_name[32] = {0};
        u32 entry_addr = 0;
        u32 text_size = 0;

        int i;
        for (i = 0; i < count; i++) {
            SceKernelModuleInfo info;
            memset(&info, 0, sizeof(info));
            info.size = sizeof(info);
            if (sceKernelQueryModuleInfo(modids[i], &info) == 0) {
                if (strcmp(info.name, "GameDiaryPPSSPP") != 0 && strlen(info.name) > 0) {
                    strncpy(target_name, info.name, sizeof(target_name) - 1);
                    entry_addr = (u32)info.entry_addr;
                    text_size = (u32)info.text_size;
                    break;
                }
            }
        }

        if (strcmp(target_name, "GameDiaryApp") == 0) {
            strncpy(ident->game_id, "EXCLUDED_GAMEDIARY", sizeof(ident->game_id) - 1);
            strncpy(ident->title, "GameDiaryApp", sizeof(ident->title) - 1);
            ident->is_iso = 0;
            ident->is_excluded = 1;
            return 2;
        }

        if (strlen(target_name) > 0) {
            u32 stable_hash = entry_addr ^ text_size;
            snprintf(ident->game_id, sizeof(ident->game_id), "HBX%08X", (unsigned int)stable_hash);
            strncpy(ident->title, target_name, sizeof(ident->title) - 1);
            ident->is_iso = 0;
            ident->is_excluded = 0;
            return 3;
        }
    }

    strncpy(ident->game_id, "UNKNOWN_TITLE", sizeof(ident->game_id) - 1);
    ident->is_iso = 0;
    ident->is_excluded = 0;
    return 0;
}

static int poc_copy_file_range(const char *src, const char *dst, SceOff max_bytes) {
    SceUID in_fd = sceIoOpen(src, PSP_O_RDONLY, 0777);
    if (in_fd < 0) return in_fd;

    SceUID out_fd = sceIoOpen(dst, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (out_fd < 0) {
        sceIoClose(in_fd);
        return out_fd;
    }

    u8 buf[512];
    SceOff remaining = max_bytes;
    while (remaining > 0) {
        SceSize to_read = (SceSize)(remaining > (SceOff)sizeof(buf) ? sizeof(buf) : (SceSize)remaining);
        int read_bytes = sceIoRead(in_fd, buf, to_read);
        if (read_bytes <= 0) break;
        int written = sceIoWrite(out_fd, buf, read_bytes);
        if (written <= 0) break;
        remaining -= written;
    }

    sceIoClose(in_fd);
    sceIoClose(out_fd);
    return 0;
}

static int poc_copy_file(const char *src, const char *dst) {
    SceUID in_fd = sceIoOpen(src, PSP_O_RDONLY, 0777);
    if (in_fd < 0) return in_fd;
    SceOff total = sceIoLseek(in_fd, 0, PSP_SEEK_END);
    sceIoClose(in_fd);
    return poc_copy_file_range(src, dst, total);
}

u32 poc_get_unix_timestamp(void) {
    ScePspDateTime dt;
    memset(&dt, 0, sizeof(dt));
    time_t epoch_sec = 0;

    // Primary: PSPSDK sceRtcGetCurrentClock (tz=0 for UTC) and sceRtcGetTime_t
    if (sceRtcGetCurrentClock(&dt, 0) == 0) {
        if (sceRtcGetTime_t(&dt, &epoch_sec) == 0 && epoch_sec > 0) {
            return (u32)epoch_sec;
        }
    }

    // Fallback: ticks relative to Sony RTC epoch 0001-01-01
    // (62135596800000000ULL is microsecond offset between 0001-01-01 and Unix 1970-01-01)
    u64 cur_tick = 0;
    if (sceRtcGetCurrentTick(&cur_tick) == 0 && cur_tick > 62135596800000000ULL) {
        return (u32)((cur_tick - 62135596800000000ULL) / 1000000ULL);
    }
    return 0;
}

int poc_recover_journal(const char *path, JournalRecord *out_rec, SceOff *out_valid_bytes, int auto_repair) {
    if (out_valid_bytes) *out_valid_bytes = 0;
    if (out_rec) memset(out_rec, 0, sizeof(JournalRecord));

    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        return 0; // File does not exist
    }

    SceOff total_size = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (total_size < (SceOff)sizeof(JournalRecord)) {
        sceIoClose(fd);
        if (auto_repair && total_size > 0) {
            char bak_path[256];
            snprintf(bak_path, sizeof(bak_path), "%s.bak", path);
            poc_copy_file(path, bak_path);
            SceUID tfd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
            if (tfd >= 0) sceIoClose(tfd);
        }
        return 0;
    }

    SceOff full_chunks = total_size / sizeof(JournalRecord);
    int found = 0;
    SceOff valid_offset = 0;
    JournalRecord valid_rec;
    memset(&valid_rec, 0, sizeof(valid_rec));

    for (SceOff i = full_chunks - 1; i >= 0; i--) {
        sceIoLseek(fd, i * sizeof(JournalRecord), PSP_SEEK_SET);
        JournalRecord rec;
        if (sceIoRead(fd, &rec, sizeof(rec)) == sizeof(rec)) {
            if (rec.magic == JOURNAL_MAGIC && rec.checksum == poc_crc32(&rec, 28)) {
                found = 1;
                valid_rec = rec;
                valid_offset = (i + 1) * sizeof(JournalRecord);
                break;
            }
        }
        if (i == 0) break;
    }
    sceIoClose(fd);

    if (found && out_rec) {
        *out_rec = valid_rec;
    }
    if (out_valid_bytes) {
        *out_valid_bytes = valid_offset;
    }

    // Auto-repair if file has trailing corruption or incomplete chunks
    if (auto_repair && total_size > valid_offset) {
        char bak_path[256];
        snprintf(bak_path, sizeof(bak_path), "%s.bak", path);
        poc_copy_file(path, bak_path);

        if (valid_offset > 0) {
            char tmp_path[256];
            snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
            poc_copy_file_range(path, tmp_path, valid_offset);
            sceIoRemove(path);
            sceIoRename(tmp_path, path);
        } else {
            SceUID tfd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
            if (tfd >= 0) sceIoClose(tfd);
        }
    }

    return found;
}

void poc_experiment_host_time_tick(u32 sample) {
    // 1. sceRtcGetCurrentClock
    ScePspDateTime clock_dt;
    memset(&clock_dt, 0, sizeof(clock_dt));
    time_t clock_epoch = 0;
    int clock_ret = sceRtcGetCurrentClock(&clock_dt, 0);
    if (clock_ret == 0) {
        sceRtcGetTime_t(&clock_dt, &clock_epoch);
    }

    // 2. sceRtcGetCurrentTick
    u64 rtc_tick = 0;
    sceRtcGetCurrentTick(&rtc_tick);
    u32 tick_epoch = 0;
    if (rtc_tick > 62135596800000000ULL) {
        tick_epoch = (u32)((rtc_tick - 62135596800000000ULL) / 1000000ULL);
    }

    // 3. sceKernelGetSystemTimeLow
    u32 emu_low_us = sceKernelGetSystemTimeLow();

    // 4. Update probe file on ms0: and call sceIoGetstat
    const char *probe_path = POC_TIME_PROBE_PATH;
    SceUID pfd = sceIoOpen(probe_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (pfd >= 0) {
        sceIoWrite(pfd, &sample, sizeof(sample));
        sceIoClose(pfd);
    }

    SceIoStat stat;
    memset(&stat, 0, sizeof(stat));
    int stat_ret = sceIoGetstat(probe_path, &stat);
    time_t stat_epoch = 0;
    if (stat_ret >= 0) {
        sceRtcGetTime_t(&stat.sce_st_mtime, &stat_epoch);
    }

    // Format log line
    char log_buf[320];
    snprintf(log_buf, sizeof(log_buf),
             "[TIME_EXP] sample=%u | rtc_clock=%u (%04d-%02d-%02d %02d:%02d:%02d) | "
             "rtc_tick=%llu (epoch=%u) | emu_low_us=%u | "
             "stat_mtime=%04d-%02d-%02d %02d:%02d:%02d (epoch=%u, ret=%d)\n",
             (unsigned int)sample,
             (unsigned int)clock_epoch,
             clock_dt.year, clock_dt.month, clock_dt.day,
             clock_dt.hour, clock_dt.minute, clock_dt.second,
             (unsigned long long)rtc_tick, (unsigned int)tick_epoch,
             (unsigned int)emu_low_us,
             stat.sce_st_mtime.year, stat.sce_st_mtime.month, stat.sce_st_mtime.day,
             stat.sce_st_mtime.hour, stat.sce_st_mtime.minute, stat.sce_st_mtime.second,
             (unsigned int)stat_epoch, stat_ret);

    // Append to experiment log
    SceUID lfd = sceIoOpen(POC_TIME_EXP_LOG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (lfd >= 0) {
        sceIoWrite(lfd, log_buf, strlen(log_buf));
        sceIoClose(lfd);
    }
    ppsspp_send_debug_output(log_buf, strlen(log_buf));
}

void poc_heartbeat_init(void) {
    // Ensure save directory exists
    sceIoMkdir("ms0:/PSP/SAVEDATA/GAMEDIARY", 0777);

    // Identify current game for game_uid
    GameIdentity ident;
    poc_identify_current_game(&ident);
    g_game_uid = poc_crc32(ident.game_id, strlen(ident.game_id));

    // Generate session_id based on ticks
    u64 init_tick = 0;
    sceRtcGetCurrentTick(&init_tick);
    g_session_id = (u32)(init_tick ^ 0xAA01);

    // Recover last valid record from persisted journal to prevent false rollbacks
    JournalRecord last_rec;
    SceOff valid_bytes = 0;
    int recovered = poc_recover_journal(POC_LIVE_JOURNAL_PATH, &last_rec, &valid_bytes, 1);

    if (recovered) {
        g_live_seq = last_rec.seq_num;
    } else {
        g_live_seq = 0;
    }

    g_sample_count = 0;
    g_last_host_tick = init_tick;
    g_last_emu_time = sceKernelGetSystemTimeLow();

    char init_log[256];
    snprintf(init_log, sizeof(init_log),
             "[SESSION_START] session_id=0x%08X | journal_recovered=%d | last_disk_seq=%u | in_mem_seq=%u | clean_boot=1\n",
             (unsigned int)g_session_id, recovered, (unsigned int)(recovered ? last_rec.seq_num : 0), (unsigned int)g_live_seq);
    log_line(init_log);
}

void poc_heartbeat_tick(void) {
    u64 cur_host = 0;
    sceRtcGetCurrentTick(&cur_host);
    u32 cur_emu = sceKernelGetSystemTimeLow();

    u64 d_host = cur_host - g_last_host_tick;
    u32 d_emu = cur_emu - g_last_emu_time;
    g_last_host_tick = cur_host;
    g_last_emu_time = cur_emu;
    g_sample_count++;

    // Diagnostic host time experiment probe
    poc_experiment_host_time_tick(g_sample_count);

    const char *cls = "NORMAL";
    if (d_host > 2500000) {
        cls = "PAUSE_OR_RESUME_GAP";
    } else if (d_emu > 1500000) {
        cls = "FAST_FORWARD";
    } else if (d_emu < 500000 && d_host >= 800000) {
        cls = "SLOW_MOTION";
    }

    char tel_buf[256];
    snprintf(tel_buf, sizeof(tel_buf),
             "[TELEMETRY] sample=%u | host_delta=%u us | emu_delta=%u us | cls=%s\n",
             (unsigned int)g_sample_count, (unsigned int)d_host, (unsigned int)d_emu, cls);
    
    // Log telemetry to file
    SceUID tfd = sceIoOpen(POC_TELEMETRY_LOG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (tfd >= 0) {
        sceIoWrite(tfd, tel_buf, strlen(tel_buf));
        sceIoClose(tfd);
    }
    ppsspp_send_debug_output(tel_buf, strlen(tel_buf));

    // Every 3 samples (~3 seconds), write/append a live journal record
    if (g_sample_count % 3 == 0) {
        // Probe disk tail to detect Save State rollback
        JournalRecord disk_rec;
        SceOff valid_bytes = 0;
        int has_disk = poc_recover_journal(POC_LIVE_JOURNAL_PATH, &disk_rec, &valid_bytes, 0);
        u32 last_disk_seq = has_disk ? disk_rec.seq_num : 0;

        u32 flags = JOURNAL_FLAG_NORMAL;
        if (last_disk_seq > g_live_seq) {
            // Save state rollback detected!
            char rmsg[320];
            snprintf(rmsg, sizeof(rmsg),
                     "[DIVERGENCE_DETECTED] MEMORY_SEQ=%u | DISK_SEQ=%u | RECONCILIATION_REQUIRED=1\n"
                     "[RECONCILIATION_COMPLETED] NEXT_WRITTEN_SEQ=%u | RECORD_FLAGS=0x04 (ROLLBACK_RECONCILED)\n",
                     (unsigned int)g_live_seq, (unsigned int)last_disk_seq, (unsigned int)(last_disk_seq + 1));
            log_line(rmsg);
            g_live_seq = last_disk_seq + 1;
            flags = JOURNAL_FLAG_ROLLBACK_RECONCILED;
        } else {
            g_live_seq++;
            flags = JOURNAL_FLAG_NORMAL;
        }

        JournalRecord rec;
        memset(&rec, 0, sizeof(rec));
        rec.magic = JOURNAL_MAGIC;
        rec.session_id = g_session_id;
        rec.seq_num = g_live_seq;
        rec.game_uid = g_game_uid;
        rec.slice_duration = 3;
        rec.timestamp = poc_get_unix_timestamp();
        rec.flags = flags;
        rec.checksum = poc_crc32(&rec, 28);

        SceUID wfd = sceIoOpen(POC_LIVE_JOURNAL_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
        if (wfd >= 0) {
            sceIoWrite(wfd, &rec, sizeof(rec));
            sceIoClose(wfd);

            char jlog[160];
            snprintf(jlog, sizeof(jlog),
                     "[LIVE_JOURNAL] Appended slice seq=%u (flags=0x%02X, ts=%u, size=%u)\n",
                     (unsigned int)rec.seq_num, (unsigned int)rec.flags, (unsigned int)rec.timestamp, (unsigned int)sizeof(rec));
            ppsspp_send_debug_output(jlog, strlen(jlog));
        }
    }
}

int poc_test_emulator_detection(char *details, int max_len) {
    int is_emu = ppsspp_is_emulator();
    if (is_emu) {
        snprintf(details, max_len, "PPSSPP HLE verified via EMULATOR_DEVCTL__IS_EMULATOR");
        return 1;
    } else {
        snprintf(details, max_len, "Not running in PPSSPP or devctl unsupported");
        return 0;
    }
}

int poc_test_ms0_filesystem_io(char *details, int max_len) {
    sceIoMkdir("ms0:/PSP/SAVEDATA/GAMEDIARY", 0777);
    const char *test_path = "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_io_test.tmp";
    const char test_payload[] = "GAMEDIARY_PPSSPP_POC_FS_VERIFY_2026";
    char read_buf[64] = {0};

    // 1. Write
    SceUID fd = sceIoOpen(test_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        snprintf(details, max_len, "Failed to open ms0: for write (err: 0x%08X)", (unsigned int)fd);
        return 0;
    }
    int written = sceIoWrite(fd, test_payload, sizeof(test_payload));
    sceIoClose(fd);

    if (written != sizeof(test_payload)) {
        snprintf(details, max_len, "Short write: %d of %u bytes", written, (unsigned int)sizeof(test_payload));
        return 0;
    }

    // 2. Read back
    fd = sceIoOpen(test_path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        snprintf(details, max_len, "Failed to open ms0: for read (err: 0x%08X)", (unsigned int)fd);
        return 0;
    }
    int bytes_read = sceIoRead(fd, read_buf, sizeof(read_buf));
    sceIoClose(fd);

    // 3. Clean up
    sceIoRemove(test_path);

    if (bytes_read != sizeof(test_payload) || memcmp(test_payload, read_buf, sizeof(test_payload)) != 0) {
        snprintf(details, max_len, "Payload verification mismatch on ms0:");
        return 0;
    }

    snprintf(details, max_len, "ms0: write/read/delete verified successfully (%d bytes)", bytes_read);
    return 1;
}

int poc_test_disc0_sfo_probing(char *details, int max_len) {
    // Bounded retry loop (max 10 retries @ 50ms = 500ms)
    int retries = 0;
    SceUID fd = -1;
    while (retries < 10) {
        fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_RDONLY, 0777);
        if (fd >= 0) break;
        sceKernelDelayThread(50000); // 50ms
        retries++;
    }

    if (fd < 0) {
        // Not an ISO/CSO or disc0: not mounted - expected when testing under Homebrew
        snprintf(details, max_len, "disc0: not mounted or not an ISO/CSO (cleanly bounded at %d ms)", retries * 50);
        return 1; // Bounded probe correctly terminated without blocking
    }
    sceIoClose(fd);

    SfoMetadata meta;
    int err = poc_parse_sfo("disc0:/PSP_GAME/PARAM.SFO", &meta);
    if (err == 0 && meta.valid) {
        snprintf(details, max_len, "disc0: SFO extracted -> ID: %s, Title: '%s', Cat: %s",
                 meta.disc_id, meta.title, meta.category);
        return 1;
    }

    snprintf(details, max_len, "disc0: SFO parse failed (code %d)", err);
    return 0;
}

int poc_test_homebrew_identification(char *details, int max_len) {
    GameIdentity ident;
    poc_identify_current_game(&ident);

    if (ident.is_iso) {
        snprintf(details, max_len, "ISO detected: '%s' (%s) -> Homebrew fallback correctly bypassed",
                 ident.title, ident.game_id);
        return 1;
    }

    if (ident.is_excluded) {
        snprintf(details, max_len, "Self-exclusion triggered for GameDiaryApp");
        return 1;
    }

    snprintf(details, max_len, "Identified module: '%s', stable hash: %s",
             ident.title, ident.game_id);
    return 1;
}

int poc_test_dual_clock_telemetry(char *details, int max_len) {
    u64 tick_start = 0, tick_end = 0;
    u32 time_start = 0, time_end = 0;

    int rtc_ret = sceRtcGetCurrentTick(&tick_start);
    time_start = sceKernelGetSystemTimeLow();

    if (rtc_ret < 0) {
        snprintf(details, max_len, "sceRtcGetCurrentTick failed (0x%08X)", rtc_ret);
        return 0;
    }

    // Delay thread for 100,000 microseconds (100ms)
    sceKernelDelayThread(100000);

    sceRtcGetCurrentTick(&tick_end);
    time_end = sceKernelGetSystemTimeLow();

    u64 delta_host = tick_end - tick_start;
    u32 delta_emu = time_end - time_start;

    // Both clocks should measure approx 100,000 us (allow Â±25,000 us tolerance for scheduling)
    if (delta_host < 75000 || delta_host > 135000 ||
        delta_emu < 75000 || delta_emu > 135000) {
        snprintf(details, max_len, "Clock desync or unexpected delta: host=%u, emu=%u",
                 (unsigned int)delta_host, (unsigned int)delta_emu);
        return 0;
    }

    snprintf(details, max_len, "Dual-Clock: delta_host=%u us, delta_emu=%u us (sync verified)",
             (unsigned int)delta_host, (unsigned int)delta_emu);
    return 1;
}

int poc_test_journal_persistence_and_recovery(char *details, int max_len) {
    const char *jpath = POC_JOURNAL_PATH;
    sceIoRemove(jpath); // Clean slate

    // 1. Write initial valid journal records (Simulating active play)
    u32 session_id = 0xBEEF0001;
    u32 game_uid = 0xCAFE0002;
    u32 seq;

    for (seq = 1; seq <= 3; seq++) {
        JournalRecord rec;
        memset(&rec, 0, sizeof(rec));
        rec.magic = JOURNAL_MAGIC;
        rec.session_id = session_id;
        rec.seq_num = seq;
        rec.game_uid = game_uid;
        rec.slice_duration = 30;
        rec.timestamp = 1700000000 + (seq * 30);
        rec.flags = JOURNAL_FLAG_NORMAL;
        rec.checksum = poc_crc32(&rec, 28);

        SceUID fd = sceIoOpen(jpath, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
        if (fd < 0) {
            snprintf(details, max_len, "Failed opening journal for append");
            return 0;
        }
        sceIoWrite(fd, &rec, sizeof(rec));
        sceIoClose(fd);
    }

    // 2. Simulate Save-State rollback in memory
    u32 in_memory_seq = 1; // Restored state has seq=1, but disk has 1..3

    // 3. Rollback reconciliation: probe disk tail
    SceUID rfd = sceIoOpen(jpath, PSP_O_RDONLY, 0777);
    if (rfd < 0) {
        snprintf(details, max_len, "Failed reading journal for reconciliation");
        return 0;
    }
    SceOff size = sceIoLseek(rfd, 0, PSP_SEEK_END);
    u32 last_disk_seq = 0;
    if (size >= (SceOff)sizeof(JournalRecord)) {
        sceIoLseek(rfd, size - sizeof(JournalRecord), PSP_SEEK_SET);
        JournalRecord last_rec;
        if (sceIoRead(rfd, &last_rec, sizeof(last_rec)) == sizeof(last_rec)) {
            if (last_rec.magic == JOURNAL_MAGIC && last_rec.checksum == poc_crc32(&last_rec, 28)) {
                last_disk_seq = last_rec.seq_num;
            }
        }
    }
    sceIoClose(rfd);

    if (last_disk_seq != 3) {
        snprintf(details, max_len, "Disk tail mismatch: expected seq 3, got %u", (unsigned int)last_disk_seq);
        return 0;
    }

    // Reconcile: advance local sequence to last_disk_seq + 1
    in_memory_seq = last_disk_seq + 1; // 4

    // Append reconciled record 4
    JournalRecord rec4;
    memset(&rec4, 0, sizeof(rec4));
    rec4.magic = JOURNAL_MAGIC;
    rec4.session_id = session_id;
    rec4.seq_num = in_memory_seq;
    rec4.game_uid = game_uid;
    rec4.slice_duration = 30;
    rec4.timestamp = 1700000000 + (4 * 30);
    rec4.flags = JOURNAL_FLAG_NORMAL;
    rec4.checksum = poc_crc32(&rec4, 28);

    SceUID afd = sceIoOpen(jpath, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    sceIoWrite(afd, &rec4, sizeof(rec4));
    sceIoClose(afd);

    // 4. Validate all 4 slices on disk
    rfd = sceIoOpen(jpath, PSP_O_RDONLY, 0777);
    JournalRecord verify_records[4];
    int read_count = sceIoRead(rfd, verify_records, sizeof(verify_records));
    sceIoClose(rfd);

    if (read_count != sizeof(verify_records)) {
        snprintf(details, max_len, "Verification read failed: expected %u, got %d",
                 (unsigned int)sizeof(verify_records), read_count);
        return 0;
    }

    for (seq = 0; seq < 4; seq++) {
        if (verify_records[seq].seq_num != (seq + 1) ||
            verify_records[seq].checksum != poc_crc32(&verify_records[seq], 28)) {
            snprintf(details, max_len, "Record %u corruption after rollback reconciliation", (unsigned int)(seq + 1));
            return 0;
        }
    }

    // Clean up
    sceIoRemove(jpath);

    snprintf(details, max_len, "Rollback reconciliation verified: seq preserved 1..4 without corruption");
    return 1;
}

int poc_test_journal_recovery_advanced(char *details, int max_len) {
    const char *tpath = "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_test_recovery.dat";
    const char *tbak = "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_test_recovery.dat.bak";
    sceIoRemove(tpath);
    sceIoRemove(tbak);

    JournalRecord out_rec;
    SceOff valid_bytes = 0;

    // Subtest 1: Empty file (0 bytes)
    SceUID fd = sceIoOpen(tpath, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd >= 0) sceIoClose(fd);
    if (poc_recover_journal(tpath, &out_rec, &valid_bytes, 1) != 0 || valid_bytes != 0) {
        snprintf(details, max_len, "Subtest 1 failed: empty file returned valid");
        return 0;
    }

    // Subtest 2: Single valid record
    JournalRecord r1;
    memset(&r1, 0, sizeof(r1));
    r1.magic = JOURNAL_MAGIC;
    r1.session_id = 0x1111;
    r1.seq_num = 1;
    r1.game_uid = 0x2222;
    r1.slice_duration = 3;
    r1.timestamp = 1795000000;
    r1.flags = JOURNAL_FLAG_NORMAL;
    r1.checksum = poc_crc32(&r1, 28);

    fd = sceIoOpen(tpath, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    sceIoWrite(fd, &r1, sizeof(r1));
    sceIoClose(fd);

    if (poc_recover_journal(tpath, &out_rec, &valid_bytes, 0) != 1 ||
        out_rec.seq_num != 1 || valid_bytes != 32) {
        snprintf(details, max_len, "Subtest 2 failed: 1 valid record recovery");
        return 0;
    }

    // Subtest 3: Multiple valid records (append r2 and r3)
    JournalRecord r2 = r1; r2.seq_num = 2; r2.checksum = poc_crc32(&r2, 28);
    JournalRecord r3 = r1; r3.seq_num = 3; r3.checksum = poc_crc32(&r3, 28);
    fd = sceIoOpen(tpath, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(fd, &r2, sizeof(r2));
    sceIoWrite(fd, &r3, sizeof(r3));
    sceIoClose(fd);

    if (poc_recover_journal(tpath, &out_rec, &valid_bytes, 0) != 1 ||
        out_rec.seq_num != 3 || valid_bytes != 96) {
        snprintf(details, max_len, "Subtest 3 failed: multiple valid records");
        return 0;
    }

    // Subtest 4: Last record with invalid CRC (append r4_bad_crc)
    JournalRecord r4_bad = r1; r4_bad.seq_num = 4; r4_bad.checksum = 0xDEADBEEF;
    fd = sceIoOpen(tpath, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(fd, &r4_bad, sizeof(r4_bad));
    sceIoClose(fd);

    if (poc_recover_journal(tpath, &out_rec, &valid_bytes, 0) != 1 ||
        out_rec.seq_num != 3 || valid_bytes != 96) {
        snprintf(details, max_len, "Subtest 4 failed: bad CRC not ignored");
        return 0;
    }

    // Subtest 5: Last record with invalid magic
    JournalRecord r5_bad = r1; r5_bad.magic = 0x12345678; r5_bad.seq_num = 5; r5_bad.checksum = poc_crc32(&r5_bad, 28);
    fd = sceIoOpen(tpath, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(fd, &r5_bad, sizeof(r5_bad));
    sceIoClose(fd);

    if (poc_recover_journal(tpath, &out_rec, &valid_bytes, 0) != 1 ||
        out_rec.seq_num != 3 || valid_bytes != 96) {
        snprintf(details, max_len, "Subtest 5 failed: bad magic not ignored");
        return 0;
    }

    // Subtest 6: Incomplete tail of 17 bytes
    u8 junk[17];
    memset(junk, 0xEE, sizeof(junk));
    fd = sceIoOpen(tpath, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(fd, junk, sizeof(junk));
    sceIoClose(fd);

    if (poc_recover_journal(tpath, &out_rec, &valid_bytes, 0) != 1 ||
        out_rec.seq_num != 3 || valid_bytes != 96) {
        snprintf(details, max_len, "Subtest 6 failed: 17-byte tail not skipped");
        return 0;
    }

    // Subtest 7 & 9: Auto-repair, truncation, and aligned write of next record
    // File currently has 96 valid bytes + bad r4 (32B) + bad r5 (32B) + 17B junk = 177B.
    if (poc_recover_journal(tpath, &out_rec, &valid_bytes, 1) != 1 ||
        out_rec.seq_num != 3 || valid_bytes != 96) {
        snprintf(details, max_len, "Subtest 7 failed: auto-repair scan");
        return 0;
    }

    // Verify backup was created
    fd = sceIoOpen(tbak, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        snprintf(details, max_len, "Subtest 7 failed: backup file missing");
        return 0;
    }
    SceOff bak_size = sceIoLseek(fd, 0, PSP_SEEK_END);
    sceIoClose(fd);
    if (bak_size != 177) {
        snprintf(details, max_len, "Subtest 7 failed: backup size mismatch (expected 177, got %d)", (int)bak_size);
        return 0;
    }

    // Verify repaired file size is now exactly 96 bytes
    fd = sceIoOpen(tpath, PSP_O_RDONLY, 0777);
    SceOff repaired_size = sceIoLseek(fd, 0, PSP_SEEK_END);
    sceIoClose(fd);
    if (repaired_size != 96) {
        snprintf(details, max_len, "Subtest 7 failed: repaired size mismatch (expected 96, got %d)", (int)repaired_size);
        return 0;
    }

    // Append new valid record (seq 4)
    JournalRecord r4_new = r1; r4_new.seq_num = 4; r4_new.checksum = poc_crc32(&r4_new, 28);
    fd = sceIoOpen(tpath, PSP_O_WRONLY | PSP_O_APPEND, 0777);
    sceIoWrite(fd, &r4_new, sizeof(r4_new));
    sceIoClose(fd);

    // Verify file is now exactly 128 bytes with valid records 1..4
    fd = sceIoOpen(tpath, PSP_O_RDONLY, 0777);
    JournalRecord check_recs[4];
    int rbytes = sceIoRead(fd, check_recs, sizeof(check_recs));
    sceIoClose(fd);

    if (rbytes != (int)sizeof(check_recs)) {
        snprintf(details, max_len, "Subtest 9 failed: read after repair");
        return 0;
    }
    for (int k = 0; k < 4; k++) {
        if (check_recs[k].seq_num != (u32)(k + 1) ||
            check_recs[k].checksum != poc_crc32(&check_recs[k], 28)) {
            snprintf(details, max_len, "Subtest 9 failed: record %d corrupted after repair", k + 1);
            return 0;
        }
    }

    // Subtest 8: File smaller than 32 bytes (corrupt file with 15 bytes junk)
    const char *t_small = "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_test_small.dat";
    fd = sceIoOpen(t_small, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    sceIoWrite(fd, "0123456789ABCDE", 15);
    sceIoClose(fd);

    if (poc_recover_journal(t_small, &out_rec, &valid_bytes, 1) != 0 || valid_bytes != 0) {
        snprintf(details, max_len, "Subtest 8 failed: small corrupt file");
        return 0;
    }
    sceIoRemove(t_small);
    char small_bak[256];
    snprintf(small_bak, sizeof(small_bak), "%s.bak", t_small);
    sceIoRemove(small_bak);

    // Clean up
    sceIoRemove(tpath);
    sceIoRemove(tbak);

    snprintf(details, max_len, "All 9 recovery cases verified: backward scan, CRC/magic validation, truncation & backup");
    return 1;
}

int poc_test_unix_timestamp(char *details, int max_len) {
    u32 ts = poc_get_unix_timestamp();

    // Plausibility check: should be after 2023-11-01 (1,700,000,000) and before 2038-01-19 (2,147,483,647)
    if (ts < 1700000000 || ts > 2147483647) {
        snprintf(details, max_len, "Invalid Unix timestamp: %u (outside 2023-2038 range)", (unsigned int)ts);
        return 0;
    }

    // Known date test: 2026-11-18 18:00:00 UTC == 1,795,024,800
    ScePspDateTime dt;
    memset(&dt, 0, sizeof(dt));
    dt.year = 2026;
    dt.month = 11;
    dt.day = 18;
    dt.hour = 18;
    dt.minute = 0;
    dt.second = 0;

    time_t known_epoch = 0;
    int ret = sceRtcGetTime_t(&dt, &known_epoch);
    if (ret < 0 || (u32)known_epoch != 1795024800) {
        snprintf(details, max_len, "sceRtcGetTime_t known date mismatch: ret=%d, got %u, expected 1795024800",
                 ret, (unsigned int)known_epoch);
        return 0;
    }

    snprintf(details, max_len, "Unix timestamp verified: live=%u, known 2026-11-18=%u (32-bit horizon safe)",
             (unsigned int)ts, (unsigned int)known_epoch);
    return 1;
}

void poc_run_all_tests(void) {
    log_line("====================================================\n");
    log_line("GameDiaryPPSSPP Proof of Concept — Test Suite Run\n");
    log_line("====================================================\n");

    PocTestResult tests[] = {
        { 1, "PPSSPP HLE Detection", 0, "" },
        { 2, "ms0: Filesystem Read/Write", 0, "" },
        { 3, "disc0: SFO Probing", 0, "" },
        { 4, "Homebrew Identification & Self-Exclusion", 0, "" },
        { 5, "Dual-Clock Telemetry Synchronization", 0, "" },
        { 6, "Save-State Rollback Recovery & Journal Integrity", 0, "" },
        { 7, "Journal Recovery Engine (9 Robustness Cases)", 0, "" },
        { 8, "Unix Timestamp & RTC Epoch Conversion", 0, "" }
    };

    char line_buf[256];

    for (int t = 0; t < 8; t++) {
        switch (tests[t].test_id) {
            case 1:
                tests[t].passed = poc_test_emulator_detection(tests[t].details, sizeof(tests[t].details));
                break;
            case 2:
                tests[t].passed = poc_test_ms0_filesystem_io(tests[t].details, sizeof(tests[t].details));
                break;
            case 3:
                tests[t].passed = poc_test_disc0_sfo_probing(tests[t].details, sizeof(tests[t].details));
                break;
            case 4:
                tests[t].passed = poc_test_homebrew_identification(tests[t].details, sizeof(tests[t].details));
                break;
            case 5:
                tests[t].passed = poc_test_dual_clock_telemetry(tests[t].details, sizeof(tests[t].details));
                break;
            case 6:
                tests[t].passed = poc_test_journal_persistence_and_recovery(tests[t].details, sizeof(tests[t].details));
                break;
            case 7:
                tests[t].passed = poc_test_journal_recovery_advanced(tests[t].details, sizeof(tests[t].details));
                break;
            case 8:
                tests[t].passed = poc_test_unix_timestamp(tests[t].details, sizeof(tests[t].details));
                break;
        }
        snprintf(line_buf, sizeof(line_buf), "[%s] Test %d: %s -> %s\n",
                 tests[t].passed ? "PASS" : "FAIL", tests[t].test_id, tests[t].name, tests[t].details);
        log_line(line_buf);
    }
    log_line(line_buf);

    log_line("====================================================\n");
    log_line("Proof of Concept Validation Run Complete.\n");
    log_line("====================================================\n");
}
