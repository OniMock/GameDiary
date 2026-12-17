/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Journal Consolidation Engine Implementation
 * -------------------------------------------------------------
 */

#include "journal_consolidator.h"
#include "journal_engine.h"
#include "clock_provider.h"
#include <string.h>
#include <stdio.h>
#include <time.h>

#define CONSOLIDATOR_GAME_CHUNK_ENTRIES 16U /* 16 * 96 = 1536 bytes */
#define CONSOLIDATOR_SESS_CHUNK_ENTRIES 64U /* 64 * 12 = 768 bytes */
#define CONSOLIDATOR_BATCH_IDS_MAX      16U /* 16 * 16 = 256 bytes */

typedef struct {
    u32 uid;
    char game_id[16];
    char game_name[64];
    char apitype_str[8];
    u8  category;
    u8  reserved[3];
} __attribute__((packed, aligned(4))) RawGameEntry;

typedef struct {
    u32 game_uid;
    u32 duration;
    u32 timestamp;
} __attribute__((packed, aligned(4))) RawSessionEntry;

typedef struct {
    u32 magic;
    u32 version;
    u32 num_entries;
    u32 next_uid;
    u32 ready_flag;
    u32 checksum;
    u32 generation_id;       /* reserved[0] */
    u32 paired_sessions_crc; /* reserved[1] */
} __attribute__((packed, aligned(4))) RawGameHeader;

/*
 * Resolve session timestamp for consolidation and pending-work detection.
 * When rec->session_start_ts > 0, return it verbatim to preserve existing identities.
 * When rec->session_start_ts == 0, rec->wall_year..wall_second (captured at flush time)
 * provide a local civil approximation converted to Unix UTC (does not recover original
 * start time if unknown, but avoids the old 31536000/year leap-year bug).
 */
static u32 consolidator_resolve_record_ts(const JournalRecordV2 *rec, u32 fallback_if_invalid) {
    if (!rec) return fallback_if_invalid;
    if (rec->session_start_ts > 0) return rec->session_start_ts;

    if (rec->wall_year >= 2020) {
        HostWallTime wt;
        memset(&wt, 0, sizeof(wt));
        wt.year = rec->wall_year;
        wt.month = (rec->wall_month >= 1 && rec->wall_month <= 12) ? rec->wall_month : 1;
        wt.day = (rec->wall_day >= 1 && rec->wall_day <= 31) ? rec->wall_day : 1;
        wt.hour = (rec->wall_hour <= 23) ? rec->wall_hour : 0;
        wt.minute = (rec->wall_minute <= 59) ? rec->wall_minute : 0;
        wt.second = (rec->wall_second <= 59) ? rec->wall_second : 0;
        wt.is_valid = 1;
        u32 utc_ts = clock_provider_wall_to_unix_ts(&wt);
        if (utc_ts > 0) return utc_ts;
    }
    return fallback_if_invalid;
}

static u32 calculate_generic_checksum(const void *data, size_t len, size_t skip_offset) {
    const u8 *bytes = (const u8 *)data;
    u32 hash = 0x811c9dc5; /* FNV-1a 32-bit offset basis */
    for (size_t i = 0; i < len; ++i) {
        if (i >= skip_offset && i < skip_offset + 4) continue;
        hash ^= bytes[i];
        hash *= 0x01000193; /* FNV prime */
    }
    return hash;
}

int journal_consolidator_init(ConsolidatorContext *ctx, const char *db_dir, const char *journals_dir) {
    if (!ctx) return GDIARY_ERR_INVALID_ARG;
    memset(ctx, 0, sizeof(ConsolidatorContext));

    const char *db = (db_dir && db_dir[0] != '\0') ? db_dir : "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = (journals_dir && journals_dir[0] != '\0') ? journals_dir : "ms0:/PSP/COMMON/GameDiary/db/journals";

    strncpy(ctx->db_dir, db, sizeof(ctx->db_dir) - 1);
    strncpy(ctx->journals_dir, jr, sizeof(ctx->journals_dir) - 1);

    char games_path[256];
    snprintf(games_path, sizeof(games_path), "%s/games.dat", ctx->db_dir);

    SceUID fd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        RawGameHeader header;
        int rd = sceIoRead(fd, &header, sizeof(RawGameHeader));
        sceIoClose(fd);
        if (rd == sizeof(RawGameHeader) && header.magic == 0x444D4147) {
            ctx->current_generation = header.generation_id;
        }
    }

    return GDIARY_OK;
}

int journal_consolidator_check_space(const ConsolidatorContext *ctx) {
    if (!ctx) return GDIARY_ERR_INVALID_ARG;

    char test_path[256];
    snprintf(test_path, sizeof(test_path), "%s/space_check.tmp", ctx->db_dir);

    SceUID fd = sceIoOpen(test_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) return GDIARY_ERR_ENOSPC;

    u8 dummy[64];
    memset(dummy, 0xEE, sizeof(dummy));
    int wr = sceIoWrite(fd, dummy, sizeof(dummy));
    sceIoClose(fd);
    sceIoRemove(test_path);

    return (wr == sizeof(dummy)) ? GDIARY_OK : GDIARY_ERR_ENOSPC;
}

int journal_consolidator_check_psp_additions(const char *sessions_path,
                                              u32 expected_crc,
                                              u32 *out_updated_crc,
                                              int *out_has_legitimate_additions) {
    if (!sessions_path || !out_updated_crc || !out_has_legitimate_additions) {
        return GDIARY_ERR_INVALID_ARG;
    }

    *out_updated_crc = 0;
    *out_has_legitimate_additions = 0;

    SceUID fd = sceIoOpen(sessions_path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        return GDIARY_ERR_NOT_FOUND;
    }

    SceOff file_size = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (file_size < 0) {
        sceIoClose(fd);
        return GDIARY_ERR_IO;
    }

    if (file_size == 0) {
        sceIoClose(fd);
        *out_updated_crc = 0;
        return GDIARY_OK;
    }

    if ((file_size % sizeof(RawSessionEntry)) != 0) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    sceIoLseek(fd, 0, PSP_SEEK_SET);
    u8 chunk[256];
    u32 actual_crc = 0;
    SceOff total_rd = 0;
    int rd;
    while ((rd = sceIoRead(fd, chunk, sizeof(chunk))) > 0) {
        actual_crc = crc32_le(actual_crc, chunk, (size_t)rd);
        total_rd += rd;
    }
    sceIoClose(fd);

    if (total_rd != file_size) {
        return GDIARY_ERR_IO;
    }

    *out_updated_crc = actual_crc;
    if (actual_crc == expected_crc) {
        *out_has_legitimate_additions = 0;
        return GDIARY_OK;
    }

    /* Valid addition check */
    *out_has_legitimate_additions = 1;
    return GDIARY_OK;
}

static int copy_file(const char *src, const char *dst) {
    SceUID rfd = sceIoOpen(src, PSP_O_RDONLY, 0777);
    if (rfd < 0) return GDIARY_ERR_IO;

    SceUID wfd = sceIoOpen(dst, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (wfd < 0) {
        sceIoClose(rfd);
        return GDIARY_ERR_IO;
    }

    u8 buf[512];
    int rd;
    while ((rd = sceIoRead(rfd, buf, sizeof(buf))) > 0) {
        int wr = sceIoWrite(wfd, buf, (SceSize)rd);
        if (wr != rd) {
            sceIoClose(rfd);
            sceIoClose(wfd);
            sceIoRemove(dst);
            return GDIARY_ERR_IO;
        }
    }
    sceIoClose(rfd);
    sceIoClose(wfd);
    sceIoSync("ms0:", 0);
    return GDIARY_OK;
}

static u32 get_file_crc(const char *path, u32 *out_size) {
    if (out_size) *out_size = 0;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;

    SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (sz <= 0) {
        sceIoClose(fd);
        return 0;
    }

    sceIoLseek(fd, 0, PSP_SEEK_SET);
    u8 chunk[256];
    u32 crc = 0;
    SceOff total_rd = 0;
    int rd;
    while ((rd = sceIoRead(fd, chunk, sizeof(chunk))) > 0) {
        crc = crc32_le(crc, chunk, (size_t)rd);
        total_rd += rd;
    }
    sceIoClose(fd);

    if (total_rd == sz) {
        if (out_size) *out_size = (u32)sz;
        return crc;
    }
    return 0;
}

static int consolidator_find_game_uid_in_file(const char *games_file,
                                              u32 num_games,
                                              const char *disc_id,
                                              u32 *out_uid) {
    if (!games_file || !disc_id || !out_uid || num_games == 0) return 0;
    *out_uid = 0;

    SceUID fd = sceIoOpen(games_file, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;

    sceIoLseek(fd, (SceOff)sizeof(RawGameHeader), PSP_SEEK_SET);
    RawGameEntry chunk[CONSOLIDATOR_GAME_CHUNK_ENTRIES];
    u32 remaining = num_games;
    while (remaining > 0) {
        u32 batch = (remaining > CONSOLIDATOR_GAME_CHUNK_ENTRIES) ? CONSOLIDATOR_GAME_CHUNK_ENTRIES : remaining;
        SceSize want = (SceSize)(batch * sizeof(RawGameEntry));
        int rd = sceIoRead(fd, chunk, want);
        if (rd <= 0) break;
        u32 got = (u32)(rd / (int)sizeof(RawGameEntry));
        for (u32 i = 0; i < got; ++i) {
            if (strcmp(chunk[i].game_id, disc_id) == 0) {
                *out_uid = chunk[i].uid;
                sceIoClose(fd);
                return 1;
            }
        }
        if (got < batch) break;
        remaining -= batch;
    }

    sceIoClose(fd);
    return 0;
}

static int consolidator_session_is_covered_in_file(const char *sessions_path,
                                                   u32 game_uid,
                                                   u32 timestamp,
                                                   u32 required_duration) {
    SceUID sfd = sceIoOpen(sessions_path, PSP_O_RDONLY, 0777);
    if (sfd < 0) return 0;

    RawSessionEntry chunk[CONSOLIDATOR_SESS_CHUNK_ENTRIES];
    int rd;
    while ((rd = sceIoRead(sfd, chunk, sizeof(chunk))) > 0) {
        u32 got = (u32)(rd / (int)sizeof(RawSessionEntry));
        for (u32 i = 0; i < got; ++i) {
            if (chunk[i].game_uid == game_uid && chunk[i].timestamp == timestamp) {
                int ok = (required_duration <= chunk[i].duration) ? 1 : 0;
                sceIoClose(sfd);
                return ok;
            }
        }
        if (rd < (int)sizeof(chunk)) break;
    }

    sceIoClose(sfd);
    return 0;
}

static void extract_disc_id_from_journal_name(const char *d_name, char disc_id[16]) {
    memset(disc_id, 0, 16);
    const char *p = d_name + 4;
    const char *dot = strstr(p, ".dat");
    size_t id_len = dot ? (size_t)(dot - p) : strlen(p);
    if (id_len >= 16U) id_len = 15U;
    memcpy(disc_id, p, id_len);
    disc_id[id_len] = '\0';
}

static void append_or_update_session(const char *sessions_path, const RawSessionEntry *se, u32 *out_new_count) {
    if (!sessions_path || !se) return;

    SceUID fd = sceIoOpen(sessions_path, PSP_O_RDWR, 0777);
    if (fd < 0) {
        /* If sessions file cannot be opened for read/write, append new */
        SceUID afd = sceIoOpen(sessions_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
        if (afd >= 0) {
            sceIoWrite(afd, se, sizeof(RawSessionEntry));
            sceIoClose(afd);
            if (out_new_count) (*out_new_count)++;
        }
        return;
    }

    SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
    int found = 0;

    if (sz > 0 && (sz % sizeof(RawSessionEntry)) == 0) {
        u32 total_entries = (u32)(sz / sizeof(RawSessionEntry));
        sceIoLseek(fd, 0, PSP_SEEK_SET);

        RawSessionEntry existing;
        for (u32 i = 0; i < total_entries; i++) {
            int rd = sceIoRead(fd, &existing, sizeof(RawSessionEntry));
            if (rd != sizeof(RawSessionEntry)) break;

            if (existing.game_uid == se->game_uid && existing.timestamp == se->timestamp) {
                /* Exact deterministic match with an existing canonical session */
                found = 1;
                if (se->duration > existing.duration) {
                    /* Journal has more validated playtime: update duration in-place */
                    sceIoLseek(fd, (SceOff)(i * sizeof(RawSessionEntry)), PSP_SEEK_SET);
                    sceIoWrite(fd, se, sizeof(RawSessionEntry));
                }
                break;
            }
        }
    }

    if (!found) {
        /* New session not present in sessions_tmp: append */
        sceIoLseek(fd, 0, PSP_SEEK_END);
        sceIoWrite(fd, se, sizeof(RawSessionEntry));
        if (out_new_count) (*out_new_count)++;
    }

    sceIoClose(fd);
}

int journal_consolidator_run(ConsolidatorContext *ctx) {
    if (!ctx) return GDIARY_ERR_INVALID_ARG;

    if (journal_consolidator_check_space(ctx) != GDIARY_OK) {
        return GDIARY_ERR_ENOSPC;
    }

    char games_path[256];
    char sessions_path[256];
    char games_tmp[256];
    char sessions_tmp[256];
    char intent_path[256];
    char manifest_path[256];
    char backup_manifest_path[256];
    char games_bak[256];
    char sessions_bak[256];

    snprintf(games_path, sizeof(games_path), "%s/games.dat", ctx->db_dir);
    snprintf(sessions_path, sizeof(sessions_path), "%s/sessions.dat", ctx->db_dir);
    snprintf(games_tmp, sizeof(games_tmp), "%s/games.tmp", ctx->db_dir);
    snprintf(sessions_tmp, sizeof(sessions_tmp), "%s/sessions.tmp", ctx->db_dir);
    snprintf(intent_path, sizeof(intent_path), "%s/consolidation.intent", ctx->db_dir);
    snprintf(manifest_path, sizeof(manifest_path), "%s/consolidation.manifest", ctx->db_dir);
    snprintf(backup_manifest_path, sizeof(backup_manifest_path), "%s/backup.manifest", ctx->db_dir);

    u32 current_gen = ctx->current_generation;
    snprintf(games_bak, sizeof(games_bak), "%s/games.gen_%u.bak", ctx->db_dir, (unsigned int)current_gen);
    snprintf(sessions_bak, sizeof(sessions_bak), "%s/sessions.gen_%u.bak", ctx->db_dir, (unsigned int)current_gen);

    /* Verify consistency of existing database if present */
    RawGameHeader current_header;
    memset(&current_header, 0, sizeof(current_header));
    int has_existing_db = 0;

    SceUID gfd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
    if (gfd >= 0) {
        int rd = sceIoRead(gfd, &current_header, sizeof(RawGameHeader));
        sceIoClose(gfd);
        if (rd == sizeof(RawGameHeader) && current_header.magic == 0x444D4147) {
            has_existing_db = 1;
            u32 sess_crc = 0;
            int has_legit = 0;
            journal_consolidator_check_psp_additions(sessions_path, current_header.paired_sessions_crc, &sess_crc, &has_legit);
            if (current_header.paired_sessions_crc != 0 && sess_crc != current_header.paired_sessions_crc && !has_legit) {
                return GDIARY_ERR_DESYNC;
            }
        }
    }

    if (current_gen == 0xFFFFFFFFU) {
        return GDIARY_ERR_UNSUPPORTED_VER;
    }
    u32 target_gen = current_gen + 1;

    /* Step B: Create Generation Backup (Atomic Snapshot) */
    if (has_existing_db) {
        copy_file(games_path, games_bak);
        copy_file(sessions_path, sessions_bak);

        u32 gbak_size = 0, sbak_size = 0;
        u32 gbak_crc = get_file_crc(games_bak, &gbak_size);
        u32 sbak_crc = get_file_crc(sessions_bak, &sbak_size);

        BackupManifest bak_man;
        memset(&bak_man, 0, sizeof(bak_man));
        bak_man.magic = BACKUP_MANIFEST_MAGIC;
        bak_man.format_version = 1;
        bak_man.manifest_size = BACKUP_MANIFEST_SIZE;
        bak_man.generation_id = current_gen;
        bak_man.games_bak_crc = gbak_crc;
        bak_man.sessions_bak_crc = sbak_crc;
        bak_man.games_size = gbak_size;
        bak_man.sessions_size = sbak_size;
        bak_man.creation_timestamp = (u64)time(NULL);

        u8 raw_bak_man[64];
        backup_manifest_pack(&bak_man, raw_bak_man);
        SceUID bmfd = sceIoOpen(backup_manifest_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (bmfd >= 0) {
            sceIoWrite(bmfd, raw_bak_man, 64);
            sceIoClose(bmfd);
            sceIoSync("ms0:", 0);
        }
    }

    /* Step C: Prepare games.tmp and sessions.tmp in streaming (zero game-count cap, zero malloc) */
    char batch_ids[CONSOLIDATOR_BATCH_IDS_MAX][16];
    u32  batch_uids[CONSOLIDATOR_BATCH_IDS_MAX];
    u32  batch_count = 0;
    memset(batch_ids, 0, sizeof(batch_ids));
    memset(batch_uids, 0, sizeof(batch_uids));

    /* Pre-collect up to 16 journal disc_ids so they are resolved in a single pass during streaming copy */
    SceUID pre_dfd = sceIoDopen(ctx->journals_dir);
    if (pre_dfd >= 0) {
        SceIoDirent dent;
        memset(&dent, 0, sizeof(dent));
        while (batch_count < CONSOLIDATOR_BATCH_IDS_MAX && sceIoDread(pre_dfd, &dent) > 0) {
            if (strncmp(dent.d_name, "jrn_", 4) == 0) {
                char did[16];
                extract_disc_id_from_journal_name(dent.d_name, did);
                if (did[0] != '\0') {
                    int dup = 0;
                    for (u32 b = 0; b < batch_count; ++b) {
                        if (strcmp(batch_ids[b], did) == 0) { dup = 1; break; }
                    }
                    if (!dup) {
                        memcpy(batch_ids[batch_count], did, 16);
                        batch_count++;
                    }
                }
            }
            memset(&dent, 0, sizeof(dent));
        }
        sceIoDclose(pre_dfd);
    }

    u32 num_games = 0;
    u32 next_uid = 1;
    u32 max_uid_seen = 0;

    SceUID gtfd = sceIoOpen(games_tmp, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (gtfd < 0) return GDIARY_ERR_IO;

    RawGameHeader placeholder_hdr;
    memset(&placeholder_hdr, 0, sizeof(placeholder_hdr));
    if (sceIoWrite(gtfd, &placeholder_hdr, sizeof(RawGameHeader)) != (int)sizeof(RawGameHeader)) {
        sceIoClose(gtfd);
        sceIoRemove(games_tmp);
        return GDIARY_ERR_IO;
    }

    if (has_existing_db) {
        SceUID egfd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
        if (egfd >= 0) {
            SceOff gsz = sceIoLseek(egfd, 0, PSP_SEEK_END);
            u32 expected_entries = current_header.num_entries;
            if (gsz >= (SceOff)sizeof(RawGameHeader)) {
                u32 max_possible = (u32)((gsz - (SceOff)sizeof(RawGameHeader)) / (SceOff)sizeof(RawGameEntry));
                if (expected_entries > max_possible) expected_entries = max_possible;
            } else {
                expected_entries = 0;
            }

            sceIoLseek(egfd, (SceOff)sizeof(RawGameHeader), PSP_SEEK_SET);
            RawGameEntry g_chunk[CONSOLIDATOR_GAME_CHUNK_ENTRIES];
            u32 remaining = expected_entries;
            while (remaining > 0) {
                u32 batch = (remaining > CONSOLIDATOR_GAME_CHUNK_ENTRIES) ? CONSOLIDATOR_GAME_CHUNK_ENTRIES : remaining;
                SceSize want = (SceSize)(batch * sizeof(RawGameEntry));
                int rd = sceIoRead(egfd, g_chunk, want);
                if (rd <= 0) break;
                u32 got = (u32)(rd / (int)sizeof(RawGameEntry));
                if (got == 0) break;

                SceSize to_write = (SceSize)(got * sizeof(RawGameEntry));
                if (sceIoWrite(gtfd, g_chunk, to_write) != (int)to_write) {
                    sceIoClose(egfd);
                    sceIoClose(gtfd);
                    sceIoRemove(games_tmp);
                    return GDIARY_ERR_IO;
                }

                for (u32 i = 0; i < got; ++i) {
                    if (g_chunk[i].uid > max_uid_seen) max_uid_seen = g_chunk[i].uid;
                    for (u32 b = 0; b < batch_count; ++b) {
                        if (batch_uids[b] == 0 && strcmp(g_chunk[i].game_id, batch_ids[b]) == 0) {
                            batch_uids[b] = g_chunk[i].uid;
                        }
                    }
                }
                num_games += got;
                if (got < batch) break;
                remaining -= batch;
            }
            sceIoClose(egfd);
        }
        next_uid = (current_header.next_uid > 0) ? current_header.next_uid : (num_games + 1U);
        if (max_uid_seen >= next_uid && max_uid_seen < 0xFFFFFFFFU) {
            next_uid = max_uid_seen + 1U;
        }
        copy_file(sessions_path, sessions_tmp);
    } else {
        /* Start with empty sessions.tmp */
        SceUID stfd = sceIoOpen(sessions_tmp, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (stfd >= 0) sceIoClose(stfd);
    }

    /* Scan journals and consolidate slices */
    u32 new_sessions_count = 0;
    SceUID dfd = sceIoDopen(ctx->journals_dir);
    if (dfd >= 0) {
        SceIoDirent dent;
        memset(&dent, 0, sizeof(dent));
        while (sceIoDread(dfd, &dent) > 0) {
            if (strncmp(dent.d_name, "jrn_", 4) != 0) {
                memset(&dent, 0, sizeof(dent));
                continue;
            }

            char jpath[512];
            snprintf(jpath, sizeof(jpath), "%s/%s", ctx->journals_dir, dent.d_name);

            JournalEngine j_eng;
            if (journal_engine_open(&j_eng, jpath) != GDIARY_OK) {
                memset(&dent, 0, sizeof(dent));
                continue;
            }

            if (j_eng.total_valid_records == 0) {
                journal_engine_close(&j_eng);
                memset(&dent, 0, sizeof(dent));
                continue;
            }

            char disc_id[16];
            extract_disc_id_from_journal_name(dent.d_name, disc_id);

            /* Resolve game_uid: check batch cache first, then streaming lookup on games.tmp */
            int found_game = 0;
            u32 game_uid = 0;
            int batch_idx = -1;
            for (u32 b = 0; b < batch_count; ++b) {
                if (strcmp(batch_ids[b], disc_id) == 0) {
                    batch_idx = (int)b;
                    if (batch_uids[b] > 0) {
                        found_game = 1;
                        game_uid = batch_uids[b];
                    }
                    break;
                }
            }
            if (!found_game && batch_idx < 0) {
                /* Overflow beyond 16 journals: close/reopen or scan games.tmp directly */
                sceIoClose(gtfd);
                found_game = consolidator_find_game_uid_in_file(games_tmp, num_games, disc_id, &game_uid);
                gtfd = sceIoOpen(games_tmp, PSP_O_RDWR, 0777);
                if (gtfd < 0) {
                    journal_engine_close(&j_eng);
                    sceIoDclose(dfd);
                    return GDIARY_ERR_IO;
                }
                sceIoLseek(gtfd, (SceOff)(sizeof(RawGameHeader) + (SceOff)num_games * (SceOff)sizeof(RawGameEntry)), PSP_SEEK_SET);
            }
            if (!found_game) {
                game_uid = next_uid++;
                RawGameEntry new_ge;
                memset(&new_ge, 0, sizeof(new_ge));
                new_ge.uid = game_uid;
                strncpy(new_ge.game_id, disc_id, sizeof(new_ge.game_id) - 1);
                snprintf(new_ge.game_name, sizeof(new_ge.game_name), "Game %s", disc_id);
                new_ge.category = 0;
                if (sceIoWrite(gtfd, &new_ge, sizeof(new_ge)) != (int)sizeof(new_ge)) {
                    journal_engine_close(&j_eng);
                    sceIoDclose(dfd);
                    sceIoClose(gtfd);
                    sceIoRemove(games_tmp);
                    return GDIARY_ERR_IO;
                }
                num_games++;
                if (batch_idx >= 0) {
                    batch_uids[batch_idx] = game_uid;
                }
            }

            /* Aggregate session durations from journal records */
            u64 current_sess_id = 0;
            u32 current_duration = 0;
            u32 current_ts = 0;

            for (u64 r = 0; r < j_eng.total_valid_records; r++) {
                JournalRecordV2 rec;
                if (journal_engine_read_at(&j_eng, r, &rec) != GDIARY_OK) break;

                if (current_sess_id != rec.session_id) {
                    if (current_sess_id != 0 && current_duration > 0) {
                        RawSessionEntry se;
                        se.game_uid = game_uid;
                        se.duration = current_duration;
                        se.timestamp = current_ts;
                        append_or_update_session(sessions_tmp, &se, &new_sessions_count);
                    }
                    current_sess_id = rec.session_id;
                    current_duration = rec.slice_duration_s;
                    current_ts = consolidator_resolve_record_ts(&rec, (u32)time(NULL));
                } else {
                    current_duration += rec.slice_duration_s;
                }
            }

            if (current_sess_id != 0 && current_duration > 0) {
                RawSessionEntry se;
                se.game_uid = game_uid;
                se.duration = current_duration;
                se.timestamp = current_ts;
                append_or_update_session(sessions_tmp, &se, &new_sessions_count);
            }

            journal_engine_close(&j_eng);
            memset(&dent, 0, sizeof(dent));
        }
        sceIoDclose(dfd);
    }

    /* Compute CRC of sessions_tmp */
    u32 sessions_tmp_size = 0;
    u32 sessions_tmp_crc = get_file_crc(sessions_tmp, &sessions_tmp_size);

    /* Finalize games.tmp with trailing backup header and primary header */
    RawGameHeader new_header;
    memset(&new_header, 0, sizeof(new_header));
    new_header.magic = 0x444D4147;
    new_header.version = 3;
    new_header.num_entries = num_games;
    new_header.next_uid = next_uid;
    new_header.ready_flag = 0x444D4147;
    new_header.generation_id = target_gen;
    new_header.paired_sessions_crc = sessions_tmp_crc;
    new_header.checksum = calculate_generic_checksum(&new_header, sizeof(RawGameHeader), offsetof(RawGameHeader, checksum));

    /* Trailing backup header required by data_loader.c */
    sceIoWrite(gtfd, &new_header, sizeof(RawGameHeader));
    /* Update primary header at offset 0 */
    sceIoLseek(gtfd, 0, PSP_SEEK_SET);
    sceIoWrite(gtfd, &new_header, sizeof(RawGameHeader));
    sceIoClose(gtfd);
    sceIoSync("ms0:", 0);

    u32 games_tmp_size = 0;
    u32 games_tmp_crc = get_file_crc(games_tmp, &games_tmp_size);

    /* Write ConsolidationIntent PREPARED */
    ConsolidationIntent intent;
    memset(&intent, 0, sizeof(intent));
    intent.intent_magic = CONSOLIDATION_INTENT_MAGIC;
    intent.format_version = 1;
    intent.intent_size = CONSOLIDATION_INTENT_SIZE;
    intent.generation_id = current_gen;
    intent.target_gen_id = target_gen;
    intent.transaction_state = TX_STATE_PREPARED;
    intent.games_tmp_crc = games_tmp_crc;
    intent.sessions_tmp_crc = sessions_tmp_crc;
    intent.games_tmp_size = games_tmp_size;
    intent.sessions_tmp_size = sessions_tmp_size;
    intent.creation_timestamp = (u64)time(NULL);

    u8 raw_intent[64];
    consolidation_intent_pack(&intent, raw_intent);
    SceUID ifd = sceIoOpen(intent_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (ifd < 0) return GDIARY_ERR_IO;
    sceIoWrite(ifd, raw_intent, 64);
    sceIoClose(ifd);
    sceIoSync("ms0:", 0);

    /* Commit Intent */
    intent.transaction_state = TX_STATE_COMMITTED;
    consolidation_intent_pack(&intent, raw_intent);
    ifd = sceIoOpen(intent_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (ifd >= 0) {
        sceIoWrite(ifd, raw_intent, 64);
        sceIoClose(ifd);
        sceIoSync("ms0:", 0);
    }

    /* Promotion: games.tmp -> games.dat, sessions.tmp -> sessions.dat */
    sceIoRemove(games_path);
    sceIoRename(games_tmp, games_path);
    sceIoRemove(sessions_path);
    sceIoRename(sessions_tmp, sessions_path);
    sceIoSync("ms0:", 0);

    /* Write ConsolidationManifest */
    ConsolidationManifest cman;
    memset(&cman, 0, sizeof(cman));
    cman.manifest_magic = CONSOLIDATION_MANIFEST_MAGIC;
    cman.format_version = 1;
    cman.manifest_size = CONSOLIDATION_MANIFEST_SIZE;
    cman.generation_id = target_gen;
    cman.games_crc = games_tmp_crc;
    cman.sessions_crc = sessions_tmp_crc;
    cman.games_size = games_tmp_size;
    cman.sessions_size = sessions_tmp_size;
    cman.last_consolidation_ts = (u64)time(NULL);

    u8 raw_cman[64];
    consolidation_manifest_pack(&cman, raw_cman);
    SceUID mfd = sceIoOpen(manifest_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (mfd >= 0) {
        sceIoWrite(mfd, raw_cman, 64);
        sceIoClose(mfd);
        sceIoSync("ms0:", 0);
    }

    /* Remove intent */
    sceIoRemove(intent_path);
    sceIoSync("ms0:", 0);

    ctx->current_generation = target_gen;
    ctx->last_consolidation_ts = cman.last_consolidation_ts;
    ctx->sessions_consolidated = new_sessions_count;
    ctx->games_updated = num_games;

    return GDIARY_OK;
}

int journal_consolidator_has_pending_work(const char *db_dir, const char *journals_dir) {
    if (!db_dir || !journals_dir) return GDIARY_ERR_INVALID_ARG;

    const char *db = (db_dir[0] != '\0') ? db_dir : "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = (journals_dir[0] != '\0') ? journals_dir : "ms0:/PSP/COMMON/GameDiary/db/journals";

    SceUID dfd = sceIoDopen(jr);
    if (dfd < 0) {
        return 0; /* No journals directory -> nothing pending */
    }

    /* Read existing games.dat header count strictly read-only (zero malloc, zero 256 cap) */
    u32 num_games = 0;
    char games_path[256];
    char sessions_path[256];
    snprintf(games_path, sizeof(games_path), "%s/games.dat", db);
    snprintf(sessions_path, sizeof(sessions_path), "%s/sessions.dat", db);
    SceUID gfd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
    if (gfd >= 0) {
        RawGameHeader ghdr;
        if (sceIoRead(gfd, &ghdr, sizeof(RawGameHeader)) == sizeof(RawGameHeader) &&
            ghdr.magic == 0x444D4147) {
            num_games = ghdr.num_entries;
        }
        sceIoClose(gfd);
    }

    int pending = 0;
    SceIoDirent dent;
    memset(&dent, 0, sizeof(dent));
    while (!pending && sceIoDread(dfd, &dent) > 0) {
        if (strncmp(dent.d_name, "jrn_", 4) != 0) {
            memset(&dent, 0, sizeof(dent));
            continue;
        }

        char jpath[512];
        snprintf(jpath, sizeof(jpath), "%s/%s", jr, dent.d_name);
        SceUID jfd = sceIoOpen(jpath, PSP_O_RDONLY, 0777);
        if (jfd < 0) {
            memset(&dent, 0, sizeof(dent));
            continue;
        }

        SceOff jsz = sceIoLseek(jfd, 0, PSP_SEEK_END);
        if (jsz <= 0) {
            sceIoClose(jfd);
            memset(&dent, 0, sizeof(dent));
            continue;
        }

        /* Partial trailing bytes -> needs tail repair */
        if ((jsz % 64) != 0) {
            sceIoClose(jfd);
            pending = 1;
            break;
        }

        char disc_id[16];
        extract_disc_id_from_journal_name(dent.d_name, disc_id);

        u32 game_uid = 0;
        int found_game = consolidator_find_game_uid_in_file(games_path, num_games, disc_id, &game_uid);

        sceIoLseek(jfd, 0, PSP_SEEK_SET);
        u64 total_records = (u64)(jsz / 64);
        u64 valid_records = 0;
        u64 current_sess_id = 0;
        u32 current_duration = 0;
        u32 current_ts = 0;

        u8 raw[64];
        for (u64 r = 0; r < total_records; r++) {
            if (sceIoRead(jfd, raw, 64) != 64) break;
            JournalRecordV2 rec;
            if (journal_record_v2_unpack(raw, &rec) != GDIARY_OK) {
                /* Corrupt tail record -> needs repair & consolidation */
                pending = 1;
                break;
            }
            valid_records++;

            if (!found_game) {
                pending = 1;
                break;
            }

            if (current_sess_id != rec.session_id) {
                if (current_sess_id != 0 && current_duration > 0) {
                    if (!consolidator_session_is_covered_in_file(sessions_path, game_uid, current_ts, current_duration)) {
                        pending = 1;
                        break;
                    }
                }
                current_sess_id = rec.session_id;
                current_duration = rec.slice_duration_s;
                current_ts = consolidator_resolve_record_ts(&rec, 0U);
            } else {
                current_duration += rec.slice_duration_s;
            }
        }

        if (!pending && current_sess_id != 0 && current_duration > 0) {
            if (!found_game) {
                pending = 1;
            } else if (!consolidator_session_is_covered_in_file(sessions_path, game_uid, current_ts, current_duration)) {
                pending = 1;
            }
        }

        if (!pending && valid_records != total_records) {
            pending = 1;
        }

        sceIoClose(jfd);
        memset(&dent, 0, sizeof(dent));
    }

    sceIoDclose(dfd);
    return pending;
}
