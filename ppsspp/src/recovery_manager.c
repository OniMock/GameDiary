/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Recovery & Database Repair Implementation
 * -------------------------------------------------------------
 */

#include "recovery_manager.h"
#include "journal_engine.h"
#include "journal_consolidator.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    u32 uid;
    char game_id[16];
    char game_name[64];
    char apitype_str[8];
    u8  category;
    u8  reserved[3];
} __attribute__((packed, aligned(4))) RecGameEntry;

typedef struct {
    u32 game_uid;
    u32 duration;
    u32 timestamp;
} __attribute__((packed, aligned(4))) RecSessionEntry;

typedef struct {
    u32 magic;
    u32 version;
    u32 num_entries;
    u32 next_uid;
    u32 ready_flag;
    u32 checksum;
    u32 generation_id;       /* reserved[0] */
    u32 paired_sessions_crc; /* reserved[1] */
} __attribute__((packed, aligned(4))) RecGameHeader;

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

static u32 calc_file_crc(const char *path, u32 *out_size) {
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

static int copy_rec_file(const char *src, const char *dst) {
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

static void safe_remove(const char *path) {
    if (path && path[0] != '\0') {
        sceIoRemove(path);
    }
}

static void safe_remove_staging_files(const char *db, const char *intent_path,
                                      const char *restore_intent_path,
                                      const char *games_restoring,
                                      const char *sessions_restoring) {
    char games_tmp[256], sessions_tmp[256];
    snprintf(games_tmp, sizeof(games_tmp), "%s/games.tmp", db);
    snprintf(sessions_tmp, sizeof(sessions_tmp), "%s/sessions.tmp", db);
    safe_remove(games_tmp);
    safe_remove(sessions_tmp);
    safe_remove(intent_path);
    safe_remove(restore_intent_path);
    safe_remove(games_restoring);
    safe_remove(sessions_restoring);
}

static void write_manifest(const char *manifest_path, u32 gen_id, const char *games_path, const char *sessions_path) {
    u32 g_size = 0, s_size = 0;
    u32 g_crc = calc_file_crc(games_path, &g_size);
    u32 s_crc = calc_file_crc(sessions_path, &s_size);

    ConsolidationManifest cman;
    memset(&cman, 0, sizeof(cman));
    cman.manifest_magic = CONSOLIDATION_MANIFEST_MAGIC;
    cman.format_version = 1;
    cman.manifest_size = CONSOLIDATION_MANIFEST_SIZE;
    cman.generation_id = gen_id;
    cman.games_crc = g_crc;
    cman.sessions_crc = s_crc;
    cman.games_size = g_size;
    cman.sessions_size = s_size;
    cman.last_consolidation_ts = (u64)time(NULL);

    u8 raw[64];
    consolidation_manifest_pack(&cman, raw);

    SceUID mfd = sceIoOpen(manifest_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (mfd >= 0) {
        sceIoWrite(mfd, raw, 64);
        sceIoClose(mfd);
        sceIoSync("ms0:", 0);
    }
}

static void write_backup_manifest(const char *backup_manifest_path, u32 gen_id,
                                  const char *games_bak, const char *sessions_bak) {
    u32 g_size = 0, s_size = 0;
    u32 g_crc = calc_file_crc(games_bak, &g_size);
    u32 s_crc = calc_file_crc(sessions_bak, &s_size);

    BackupManifest bman;
    memset(&bman, 0, sizeof(bman));
    bman.magic = BACKUP_MANIFEST_MAGIC;
    bman.format_version = 1;
    bman.manifest_size = BACKUP_MANIFEST_SIZE;
    bman.generation_id = gen_id;
    bman.games_bak_crc = g_crc;
    bman.sessions_bak_crc = s_crc;
    bman.games_size = g_size;
    bman.sessions_size = s_size;
    bman.creation_timestamp = (u64)time(NULL);

    u8 raw[64];
    backup_manifest_pack(&bman, raw);

    SceUID bmfd = sceIoOpen(backup_manifest_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (bmfd >= 0) {
        sceIoWrite(bmfd, raw, 64);
        sceIoClose(bmfd);
        sceIoSync("ms0:", 0);
    }
}

static int validate_external_database(const char *games_path, const char *sessions_path,
                                      RecGameHeader *out_header, u32 *out_sess_crc,
                                      u32 *out_sess_count,
                                      char *incoherence_reason, size_t reason_size) {
    if (!games_path || !sessions_path || !out_header || !out_sess_crc) return GDIARY_ERR_INVALID_ARG;
    memset(out_header, 0, sizeof(RecGameHeader));
    *out_sess_crc = 0;
    if (out_sess_count) *out_sess_count = 0;

    SceUID gfd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
    if (gfd < 0) {
        if (incoherence_reason) snprintf(incoherence_reason, reason_size, "cannot open games.dat");
        return GDIARY_ERR_NOT_FOUND;
    }

    SceOff gsz = sceIoLseek(gfd, 0, PSP_SEEK_END);
    if (gsz < (SceOff)sizeof(RecGameHeader)) {
        sceIoClose(gfd);
        if (incoherence_reason) snprintf(incoherence_reason, reason_size, "games.dat smaller than header (sz=%lld)", (long long)gsz);
        return GDIARY_ERR_CORRUPT;
    }

    sceIoLseek(gfd, 0, PSP_SEEK_SET);
    RecGameHeader prim_hdr;
    if (sceIoRead(gfd, &prim_hdr, sizeof(RecGameHeader)) != sizeof(RecGameHeader)) {
        sceIoClose(gfd);
        if (incoherence_reason) snprintf(incoherence_reason, reason_size, "failed to read primary header");
        return GDIARY_ERR_IO;
    }

    /* 1. Header Validation: Magic, Version strictly 3, Ready Flag, Checksum */
    if (prim_hdr.magic != 0x444D4147) {
        sceIoClose(gfd);
        if (incoherence_reason) snprintf(incoherence_reason, reason_size, "bad primary magic 0x%08X", (unsigned int)prim_hdr.magic);
        return GDIARY_ERR_CORRUPT;
    }
    if (prim_hdr.version != 3) {
        sceIoClose(gfd);
        if (incoherence_reason) snprintf(incoherence_reason, reason_size, "unsupported version %u (only version 3 supported)", (unsigned int)prim_hdr.version);
        return GDIARY_ERR_CORRUPT;
    }
    if (prim_hdr.ready_flag != 0x444D4147) {
        sceIoClose(gfd);
        if (incoherence_reason) snprintf(incoherence_reason, reason_size, "incomplete write: ready_flag=0x%08X", (unsigned int)prim_hdr.ready_flag);
        return GDIARY_ERR_CORRUPT;
    }

    u32 expected_chk = calculate_generic_checksum(&prim_hdr, sizeof(RecGameHeader), offsetof(RecGameHeader, checksum));
    if (prim_hdr.checksum != expected_chk) {
        sceIoClose(gfd);
        if (incoherence_reason) snprintf(incoherence_reason, reason_size, "checksum mismatch (0x%08X vs expected 0x%08X)", (unsigned int)prim_hdr.checksum, (unsigned int)expected_chk);
        return GDIARY_ERR_CORRUPT;
    }

    /* 2. File size and trailing backup header validation */
    if (prim_hdr.num_entries == 0) {
        if (gsz != (SceOff)sizeof(RecGameHeader) && gsz != (SceOff)(sizeof(RecGameHeader) * 2)) {
            sceIoClose(gfd);
            if (incoherence_reason) snprintf(incoherence_reason, reason_size, "empty games.dat unexpected size %lld", (long long)gsz);
            return GDIARY_ERR_CORRUPT;
        }
    } else {
        SceOff expected_sz = (SceOff)(sizeof(RecGameHeader) + (SceOff)prim_hdr.num_entries * sizeof(RecGameEntry) + sizeof(RecGameHeader));
        if (gsz != expected_sz) {
            sceIoClose(gfd);
            if (incoherence_reason) snprintf(incoherence_reason, reason_size, "games.dat size %lld != expected %lld for %u entries", (long long)gsz, (long long)expected_sz, (unsigned int)prim_hdr.num_entries);
            return GDIARY_ERR_CORRUPT;
        }

        /* Read trailing backup header */
        sceIoLseek(gfd, gsz - (SceOff)sizeof(RecGameHeader), PSP_SEEK_SET);
        RecGameHeader trail_hdr;
        if (sceIoRead(gfd, &trail_hdr, sizeof(RecGameHeader)) != sizeof(RecGameHeader)) {
            sceIoClose(gfd);
            if (incoherence_reason) snprintf(incoherence_reason, reason_size, "failed to read trailing backup header");
            return GDIARY_ERR_IO;
        }

        if (trail_hdr.magic != prim_hdr.magic ||
            trail_hdr.version != prim_hdr.version ||
            trail_hdr.num_entries != prim_hdr.num_entries ||
            trail_hdr.ready_flag != prim_hdr.ready_flag ||
            trail_hdr.checksum != prim_hdr.checksum) {
            sceIoClose(gfd);
            if (incoherence_reason) snprintf(incoherence_reason, reason_size, "trailing header mismatch with primary");
            return GDIARY_ERR_CORRUPT;
        }
    }

    /* 3. Read and validate entries in games.dat */
    u32 *valid_uids = NULL;
    if (prim_hdr.num_entries > 0) {
        valid_uids = (u32 *)malloc(prim_hdr.num_entries * sizeof(u32));
        if (!valid_uids) {
            sceIoClose(gfd);
            if (incoherence_reason) snprintf(incoherence_reason, reason_size, "out of memory allocating UID validation table");
            return GDIARY_ERR_NOMEM;
        }

        sceIoLseek(gfd, sizeof(RecGameHeader), PSP_SEEK_SET);
        for (u32 i = 0; i < prim_hdr.num_entries; i++) {
            RecGameEntry ge;
            if (sceIoRead(gfd, &ge, sizeof(RecGameEntry)) != sizeof(RecGameEntry)) {
                free(valid_uids);
                sceIoClose(gfd);
                if (incoherence_reason) snprintf(incoherence_reason, reason_size, "failed reading entry %u", (unsigned int)i);
                return GDIARY_ERR_IO;
            }

            if (ge.uid == 0 || ge.uid >= prim_hdr.next_uid) {
                free(valid_uids);
                sceIoClose(gfd);
                if (incoherence_reason) snprintf(incoherence_reason, reason_size, "entry %u invalid uid=%u (next_uid=%u)", (unsigned int)i, (unsigned int)ge.uid, (unsigned int)prim_hdr.next_uid);
                return GDIARY_ERR_CORRUPT;
            }

            /* Duplicate UID check */
            for (u32 j = 0; j < i; j++) {
                if (valid_uids[j] == ge.uid) {
                    free(valid_uids);
                    sceIoClose(gfd);
                    if (incoherence_reason) snprintf(incoherence_reason, reason_size, "duplicate game uid=%u at index %u", (unsigned int)ge.uid, (unsigned int)i);
                    return GDIARY_ERR_CORRUPT;
                }
            }
            valid_uids[i] = ge.uid;

            if (ge.game_id[0] == '\0') {
                free(valid_uids);
                sceIoClose(gfd);
                if (incoherence_reason) snprintf(incoherence_reason, reason_size, "entry %u empty game_id", (unsigned int)i);
                return GDIARY_ERR_CORRUPT;
            }
        }
    }
    sceIoClose(gfd);

    /* 4. Validate sessions.dat & referential integrity */
    u32 sess_crc = 0;
    u32 sess_count = 0;
    SceUID sfd = sceIoOpen(sessions_path, PSP_O_RDONLY, 0777);
    if (sfd >= 0) {
        SceOff ssz = sceIoLseek(sfd, 0, PSP_SEEK_END);
        if (ssz > 0) {
            if ((ssz % sizeof(RecSessionEntry)) != 0) {
                if (valid_uids) free(valid_uids);
                sceIoClose(sfd);
                if (incoherence_reason) snprintf(incoherence_reason, reason_size, "sessions.dat size %lld not multiple of %zu", (long long)ssz, sizeof(RecSessionEntry));
                return GDIARY_ERR_CORRUPT;
            }

            u8 *sbuf = (u8 *)malloc((size_t)ssz);
            if (!sbuf) {
                if (valid_uids) free(valid_uids);
                sceIoClose(sfd);
                if (incoherence_reason) snprintf(incoherence_reason, reason_size, "out of memory allocating session buffer");
                return GDIARY_ERR_NOMEM;
            }

            sceIoLseek(sfd, 0, PSP_SEEK_SET);
            int srd = sceIoRead(sfd, sbuf, (SceSize)ssz);
            sceIoClose(sfd);
            if (srd != (int)ssz) {
                free(sbuf);
                if (valid_uids) free(valid_uids);
                if (incoherence_reason) snprintf(incoherence_reason, reason_size, "failed reading sessions.dat");
                return GDIARY_ERR_IO;
            }

            sess_crc = crc32_le(0, sbuf, (size_t)ssz);
            sess_count = (u32)(ssz / sizeof(RecSessionEntry));

            /* Check referential integrity: every session's game_uid must exist in valid_uids */
            for (u32 s = 0; s < sess_count; s++) {
                const RecSessionEntry *se = (const RecSessionEntry *)(sbuf + s * sizeof(RecSessionEntry));
                int found = 0;
                for (u32 g = 0; g < prim_hdr.num_entries; g++) {
                    if (valid_uids && valid_uids[g] == se->game_uid) {
                        found = 1;
                        break;
                    }
                }
                if (!found) {
                    if (incoherence_reason) snprintf(incoherence_reason, reason_size, "orphan session %u references non-existent game_uid %u", (unsigned int)s, (unsigned int)se->game_uid);
                    free(sbuf);
                    if (valid_uids) free(valid_uids);
                    return GDIARY_ERR_CORRUPT;
                }
                if (se->duration >= 1000000000U) {
                    if (incoherence_reason) snprintf(incoherence_reason, reason_size, "session %u duration sanity failed (%u)", (unsigned int)s, (unsigned int)se->duration);
                    free(sbuf);
                    if (valid_uids) free(valid_uids);
                    return GDIARY_ERR_CORRUPT;
                }
            }
            free(sbuf);
        } else {
            sceIoClose(sfd);
        }
    }

    if (valid_uids) free(valid_uids);
    *out_header = prim_hdr;
    *out_sess_crc = sess_crc;
    if (out_sess_count) *out_sess_count = sess_count;
    return GDIARY_OK;
}

static int adopt_external_database_transactional(const char *db,
                                                 const char *games_path,
                                                 const char *sessions_path,
                                                 const char *manifest_path,
                                                 const char *backup_manifest_path,
                                                 RecGameHeader *header,
                                                 u32 sess_crc,
                                                 u32 *out_promoted_gen) {
    if (!db || !games_path || !sessions_path || !manifest_path || !backup_manifest_path || !header || !out_promoted_gen) {
        return GDIARY_ERR_INVALID_ARG;
    }

    /* 1. Determine target generation: strictly monotonic advancement */
    u32 current_highest_gen = 0;
    SceUID mfd = sceIoOpen(manifest_path, PSP_O_RDONLY, 0777);
    if (mfd >= 0) {
        u8 mraw[64];
        if (sceIoRead(mfd, mraw, 64) == 64) {
            ConsolidationManifest cman;
            if (consolidation_manifest_unpack(mraw, &cman) == GDIARY_OK) {
                if (cman.generation_id > current_highest_gen) current_highest_gen = cman.generation_id;
            }
        }
        sceIoClose(mfd);
    }
    SceUID bmfd = sceIoOpen(backup_manifest_path, PSP_O_RDONLY, 0777);
    if (bmfd >= 0) {
        u8 bmraw[64];
        if (sceIoRead(bmfd, bmraw, 64) == 64) {
            BackupManifest bman;
            if (backup_manifest_unpack(bmraw, &bman) == GDIARY_OK) {
                if (bman.generation_id > current_highest_gen) current_highest_gen = bman.generation_id;
            }
        }
        sceIoClose(bmfd);
    }
    u32 new_gen = current_highest_gen + 1;
    if (new_gen == 0) new_gen = 1;

    /* 2. Create staged snapshots in temporary files first */
    char gbak_tmp[256], sbak_tmp[256];
    char gbak_final[256], sbak_final[256];
    snprintf(gbak_tmp, sizeof(gbak_tmp), "%s/games.gen_%u.bak.tmp", db, (unsigned int)new_gen);
    snprintf(sbak_tmp, sizeof(sbak_tmp), "%s/sessions.gen_%u.bak.tmp", db, (unsigned int)new_gen);
    snprintf(gbak_final, sizeof(gbak_final), "%s/games.gen_%u.bak", db, (unsigned int)new_gen);
    snprintf(sbak_final, sizeof(sbak_final), "%s/sessions.gen_%u.bak", db, (unsigned int)new_gen);

    safe_remove(gbak_tmp);
    safe_remove(sbak_tmp);

    if (copy_rec_file(games_path, gbak_tmp) != GDIARY_OK) {
        safe_remove(gbak_tmp);
        return GDIARY_ERR_IO;
    }
    if (copy_rec_file(sessions_path, sbak_tmp) != GDIARY_OK) {
        safe_remove(gbak_tmp);
        safe_remove(sbak_tmp);
        return GDIARY_ERR_IO;
    }
    sceIoSync("ms0:", 0);

    /* 3. Verify staged snapshots */
    u32 gbak_sz = 0, sbak_sz = 0;
    u32 gbak_crc = calc_file_crc(gbak_tmp, &gbak_sz);
    u32 sbak_crc = calc_file_crc(sbak_tmp, &sbak_sz);

    u32 orig_gsz = 0, orig_ssz = 0;
    u32 orig_gcrc = calc_file_crc(games_path, &orig_gsz);
    u32 orig_scrc = calc_file_crc(sessions_path, &orig_ssz);

    if (gbak_sz != orig_gsz || gbak_crc != orig_gcrc ||
        sbak_sz != orig_ssz || sbak_crc != orig_scrc) {
        safe_remove(gbak_tmp);
        safe_remove(sbak_tmp);
        return GDIARY_ERR_IO;
    }

    /* 4. Promote temporary snapshots to permanent generation backups */
    safe_remove(gbak_final);
    safe_remove(sbak_final);
    if (sceIoRename(gbak_tmp, gbak_final) < 0 ||
        sceIoRename(sbak_tmp, sbak_final) < 0) {
        safe_remove(gbak_tmp);
        safe_remove(sbak_tmp);
        return GDIARY_ERR_IO;
    }
    sceIoSync("ms0:", 0);

    /* 5. Write official backup.manifest for new generation BEFORE modifying games.dat
     * This ensures that if a crash occurs while updating games.dat headers, Tier 2
     * recovery will restore the newly adopted data from gbak_final rather than rolling
     * back to an older generation! */
    write_backup_manifest(backup_manifest_path, new_gen, gbak_final, sbak_final);

    /* 6. Update headers in games.dat to officially bind to new generation & paired sessions CRC */
    header->generation_id = new_gen;
    header->paired_sessions_crc = sess_crc;
    header->checksum = calculate_generic_checksum(header, sizeof(RecGameHeader), offsetof(RecGameHeader, checksum));

    SceUID gwfd = sceIoOpen(games_path, PSP_O_RDWR, 0777);
    if (gwfd < 0) return GDIARY_ERR_IO;
    sceIoLseek(gwfd, 0, PSP_SEEK_SET);
    sceIoWrite(gwfd, header, sizeof(RecGameHeader));
    SceOff fsz = sceIoLseek(gwfd, 0, PSP_SEEK_END);
    if (fsz > (SceOff)sizeof(RecGameHeader)) {
        sceIoLseek(gwfd, fsz - (SceOff)sizeof(RecGameHeader), PSP_SEEK_SET);
        sceIoWrite(gwfd, header, sizeof(RecGameHeader));
    }
    sceIoClose(gwfd);
    sceIoSync("ms0:", 0);

    /* 7. Write official consolidation.manifest for new generation */
    write_manifest(manifest_path, new_gen, games_path, sessions_path);
    sceIoSync("ms0:", 0);

    *out_promoted_gen = new_gen;
    return GDIARY_OK;
}

static int do_clean_init(const char *db, const char *games_path, const char *sessions_path,
                         const char *manifest_path, const char *backup_manifest_path) {
    RecGameHeader header;
    memset(&header, 0, sizeof(header));
    header.magic = 0x444D4147;
    header.version = 3;
    header.num_entries = 0;
    header.next_uid = 1;
    header.ready_flag = 0x444D4147;
    header.generation_id = 1;
    header.paired_sessions_crc = 0;
    header.checksum = calculate_generic_checksum(&header, sizeof(header), offsetof(RecGameHeader, checksum));

    SceUID gfd = sceIoOpen(games_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (gfd < 0) return GDIARY_ERR_IO;
    sceIoWrite(gfd, &header, sizeof(header));
    sceIoClose(gfd);

    SceUID sfd = sceIoOpen(sessions_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (sfd >= 0) sceIoClose(sfd);

    sceIoSync("ms0:", 0);
    write_manifest(manifest_path, 1, games_path, sessions_path);

    if (db && backup_manifest_path) {
        char gbak1[256], sbak1[256];
        snprintf(gbak1, sizeof(gbak1), "%s/games.gen_1.bak", db);
        snprintf(sbak1, sizeof(sbak1), "%s/sessions.gen_1.bak", db);
        if (copy_rec_file(games_path, gbak1) == GDIARY_OK &&
            copy_rec_file(sessions_path, sbak1) == GDIARY_OK) {
            write_backup_manifest(backup_manifest_path, 1, gbak1, sbak1);
        }
    }
    return GDIARY_OK;
}

int recovery_manager_check_and_recover(const char *db_dir,
                                       const char *journals_dir,
                                       RecoveryResult *out_result) {
    if (!out_result) return GDIARY_ERR_INVALID_ARG;
    memset(out_result, 0, sizeof(RecoveryResult));
    out_result->status = RECOVERY_FAILED;

    const char *db = (db_dir && db_dir[0] != '\0') ? db_dir : "ms0:/PSP/COMMON/GameDiary/db";
    const char *jr = (journals_dir && journals_dir[0] != '\0') ? journals_dir : "ms0:/PSP/COMMON/GameDiary/db/journals";

    char games_path[256];
    char sessions_path[256];
    char manifest_path[256];
    char intent_path[256];
    char restore_intent_path[256];
    char backup_manifest_path[256];
    char games_restoring[256];
    char sessions_restoring[256];

    snprintf(games_path, sizeof(games_path), "%s/games.dat", db);
    snprintf(sessions_path, sizeof(sessions_path), "%s/sessions.dat", db);
    snprintf(manifest_path, sizeof(manifest_path), "%s/consolidation.manifest", db);
    snprintf(intent_path, sizeof(intent_path), "%s/consolidation.intent", db);
    snprintf(restore_intent_path, sizeof(restore_intent_path), "%s/restore.intent", db);
    snprintf(backup_manifest_path, sizeof(backup_manifest_path), "%s/backup.manifest", db);
    snprintf(games_restoring, sizeof(games_restoring), "%s/games.restoring", db);
    snprintf(sessions_restoring, sizeof(sessions_restoring), "%s/sessions.restoring", db);

    /* Check Step 1: games.dat and sessions.dat internal coherence */
    char incoherence_reason[128] = "unknown";
    RecGameHeader g_header;
    memset(&g_header, 0, sizeof(g_header));

    SceUID gfd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
    if (gfd < 0) {
        snprintf(incoherence_reason, sizeof(incoherence_reason), "games.dat open failed fd=%d", gfd);
    } else {
        int rd = sceIoRead(gfd, &g_header, sizeof(RecGameHeader));
        sceIoClose(gfd);

        if (rd != sizeof(RecGameHeader) || g_header.magic != 0x444D4147) {
            snprintf(incoherence_reason, sizeof(incoherence_reason), "games.dat header invalid rd=%d magic=0x%08X", rd, (unsigned int)g_header.magic);
        } else {
            /* Check if we already have an established generation matching backup.manifest */
            BackupManifest bman_check;
            memset(&bman_check, 0, sizeof(bman_check));
            int has_bman = 0;
            SceUID bmfd = sceIoOpen(backup_manifest_path, PSP_O_RDONLY, 0777);
            if (bmfd >= 0) {
                u8 bmraw[64];
                if (sceIoRead(bmfd, bmraw, 64) == 64 && backup_manifest_unpack(bmraw, &bman_check) == GDIARY_OK) {
                    has_bman = 1;
                }
                sceIoClose(bmfd);
            }

            /* Fast path: If database has generation_id >= 1 and matches existing backup.manifest: */
            if (g_header.generation_id >= 1 && has_bman && bman_check.generation_id == g_header.generation_id) {
                u32 sess_crc = 0;
                int has_legit = 0;
                int chk = journal_consolidator_check_psp_additions(sessions_path, g_header.paired_sessions_crc, &sess_crc, &has_legit);

                if (chk != GDIARY_OK) {
                    snprintf(incoherence_reason, sizeof(incoherence_reason), "check_psp_additions failed chk=%d paired_crc=0x%08X", chk, (unsigned int)g_header.paired_sessions_crc);
                } else if (sess_crc != g_header.paired_sessions_crc && !has_legit) {
                    snprintf(incoherence_reason, sizeof(incoherence_reason), "desync: sess_crc=0x%08X paired_crc=0x%08X has_legit=0", (unsigned int)sess_crc, (unsigned int)g_header.paired_sessions_crc);
                } else {
                    if (has_legit && sess_crc != g_header.paired_sessions_crc) {
                        /* Update paired_sessions_crc in games.dat header */
                        g_header.paired_sessions_crc = sess_crc;
                        g_header.checksum = calculate_generic_checksum(&g_header, sizeof(RecGameHeader), offsetof(RecGameHeader, checksum));
                        SceUID gwfd = sceIoOpen(games_path, PSP_O_RDWR, 0777);
                        if (gwfd >= 0) {
                            sceIoLseek(gwfd, 0, PSP_SEEK_SET);
                            sceIoWrite(gwfd, &g_header, sizeof(RecGameHeader));
                            SceOff fsz = sceIoLseek(gwfd, 0, PSP_SEEK_END);
                            if (fsz > (SceOff)sizeof(RecGameHeader)) {
                                sceIoLseek(gwfd, fsz - (SceOff)sizeof(RecGameHeader), PSP_SEEK_SET);
                                sceIoWrite(gwfd, &g_header, sizeof(RecGameHeader));
                            }
                            sceIoClose(gwfd);
                            sceIoSync("ms0:", 0);
                        }
                    }

                    /* Verify consolidation.manifest */
                    int manifest_ok = 0;
                    SceUID mfd = sceIoOpen(manifest_path, PSP_O_RDONLY, 0777);
                    if (mfd >= 0) {
                        u8 mraw[64];
                        int mrd = sceIoRead(mfd, mraw, 64);
                        sceIoClose(mfd);
                        ConsolidationManifest cman;
                        if (mrd == 64 && consolidation_manifest_unpack(mraw, &cman) == GDIARY_OK) {
                            if (cman.generation_id == g_header.generation_id) {
                                manifest_ok = 1;
                            }
                        }
                    }

                    if (!manifest_ok) {
                        /* REC-09: Regenerate consolidation.manifest */
                        write_manifest(manifest_path, g_header.generation_id, games_path, sessions_path);
                    }

                    /* Clean dangling staging files */
                    safe_remove_staging_files(db, intent_path, restore_intent_path, games_restoring, sessions_restoring);

                    out_result->status = RECOVERY_STABLE_GEN;
                    out_result->generation_id = g_header.generation_id;
                    out_result->games_count = g_header.num_entries;
                    SceUID sfd_cnt = sceIoOpen(sessions_path, PSP_O_RDONLY, 0777);
                    if (sfd_cnt >= 0) {
                        SceOff ssz_cnt = sceIoLseek(sfd_cnt, 0, PSP_SEEK_END);
                        sceIoClose(sfd_cnt);
                        if (ssz_cnt > 0) out_result->sessions_count = (u32)(ssz_cnt / sizeof(RecSessionEntry));
                    }
                    snprintf(out_result->details, sizeof(out_result->details), "Stable generation %u confirmed", (unsigned int)g_header.generation_id);
                    return GDIARY_OK;
                }
            } else {
                /* External update branch: g_header.generation_id == 0 (Homebrew import / addition) OR desynced.
                 * Run conservative deep validation to check if this is a legitimate external update. */
                RecGameHeader valid_header;
                u32 sess_crc = 0;
                u32 sess_count = 0;
                int val_res = validate_external_database(games_path, sessions_path, &valid_header, &sess_crc, &sess_count,
                                                         incoherence_reason, sizeof(incoherence_reason));
                if (val_res == GDIARY_OK) {
                    u32 promoted_gen = 0;
                    int adopt_res = adopt_external_database_transactional(db, games_path, sessions_path,
                                                                         manifest_path, backup_manifest_path,
                                                                         &valid_header, sess_crc, &promoted_gen);
                    if (adopt_res == GDIARY_OK) {
                        safe_remove_staging_files(db, intent_path, restore_intent_path, games_restoring, sessions_restoring);

                        out_result->status = RECOVERY_STABLE_GEN;
                        out_result->generation_id = promoted_gen;
                        out_result->games_count = valid_header.num_entries;
                        out_result->sessions_count = sess_count;
                        snprintf(out_result->details, sizeof(out_result->details), "Adopted valid external database (Gen %u)", (unsigned int)promoted_gen);
                        return GDIARY_OK;
                    } else {
                        snprintf(incoherence_reason, sizeof(incoherence_reason), "adopt_external_database_transactional failed ret=%d", adopt_res);
                    }
                }
            }
        }
    }

    /* Database is inconsistent! Check restore.intent */
    SceUID rifd = sceIoOpen(restore_intent_path, PSP_O_RDONLY, 0777);
    if (rifd >= 0) {
        u8 riraw[64];
        int rird = sceIoRead(rifd, riraw, 64);
        sceIoClose(rifd);
        RestoreIntent rintent;
        if (rird == 64 && restore_intent_unpack(riraw, &rintent) == GDIARY_OK) {
            if (rintent.transaction_state == TX_STATE_COMMITTED) {
                /* Roll-forward *.restoring -> *.dat */
                sceIoRemove(games_path);
                sceIoRename(games_restoring, games_path);
                sceIoRemove(sessions_path);
                sceIoRename(sessions_restoring, sessions_path);
                sceIoSync("ms0:", 0);

                write_manifest(manifest_path, rintent.target_gen_id, games_path, sessions_path);
                sceIoRemove(restore_intent_path);

                out_result->status = RECOVERY_ROLL_FORWARD;
                out_result->generation_id = rintent.target_gen_id;
                snprintf(out_result->details, sizeof(out_result->details), "Roll-forward restore to gen %u completed", (unsigned int)rintent.target_gen_id);
                return GDIARY_OK;
            } else {
                /* Abort prepared restore */
                sceIoRemove(games_restoring);
                sceIoRemove(sessions_restoring);
                sceIoRemove(restore_intent_path);
            }
        } else {
            sceIoRemove(restore_intent_path);
        }
    }

    /* Tier 2: Check backup.manifest */
    SceUID bmfd = sceIoOpen(backup_manifest_path, PSP_O_RDONLY, 0777);
    if (bmfd >= 0) {
        u8 bmraw[64];
        int bmrd = sceIoRead(bmfd, bmraw, 64);
        sceIoClose(bmfd);

        BackupManifest bman;
        if (bmrd == 64 && backup_manifest_unpack(bmraw, &bman) == GDIARY_OK) {
            char gbak[256], sbak[256];
            snprintf(gbak, sizeof(gbak), "%s/games.gen_%u.bak", db, (unsigned int)bman.generation_id);
            snprintf(sbak, sizeof(sbak), "%s/sessions.gen_%u.bak", db, (unsigned int)bman.generation_id);

            u32 gbak_sz = 0, sbak_sz = 0;
            u32 gbak_crc = calc_file_crc(gbak, &gbak_sz);
            u32 sbak_crc = calc_file_crc(sbak, &sbak_sz);

            if (gbak_crc == bman.games_bak_crc && sbak_crc == bman.sessions_bak_crc) {
                /* Execute full restore.intent protocol */
                RestoreIntent rintent;
                memset(&rintent, 0, sizeof(rintent));
                rintent.intent_magic = RESTORE_INTENT_MAGIC;
                rintent.format_version = 1;
                rintent.intent_size = RESTORE_INTENT_SIZE;
                rintent.target_gen_id = bman.generation_id;
                rintent.transaction_state = TX_STATE_PREPARED;
                rintent.games_bak_crc = gbak_crc;
                rintent.sessions_bak_crc = sbak_crc;
                rintent.games_bak_size = gbak_sz;
                rintent.sessions_bak_size = sbak_sz;
                rintent.creation_timestamp = (u64)time(NULL);

                u8 riraw[64];
                restore_intent_pack(&rintent, riraw);
                SceUID rif = sceIoOpen(restore_intent_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
                if (rif >= 0) {
                    sceIoWrite(rif, riraw, 64);
                    sceIoClose(rif);
                }

                copy_rec_file(gbak, games_restoring);
                copy_rec_file(sbak, sessions_restoring);

                rintent.transaction_state = TX_STATE_COMMITTED;
                restore_intent_pack(&rintent, riraw);
                rif = sceIoOpen(restore_intent_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
                if (rif >= 0) {
                    sceIoWrite(rif, riraw, 64);
                    sceIoClose(rif);
                }

                sceIoRemove(games_path);
                sceIoRename(games_restoring, games_path);
                sceIoRemove(sessions_path);
                sceIoRename(sessions_restoring, sessions_path);
                sceIoSync("ms0:", 0);

                write_manifest(manifest_path, bman.generation_id, games_path, sessions_path);
                sceIoRemove(restore_intent_path);

                out_result->status = RECOVERY_TIER2_RESTORE;
                out_result->generation_id = bman.generation_id;
                RecGameHeader rhdr;
                SceUID grfd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
                if (grfd >= 0) {
                    if (sceIoRead(grfd, &rhdr, sizeof(rhdr)) == sizeof(rhdr)) {
                        out_result->games_count = rhdr.num_entries;
                    }
                    sceIoClose(grfd);
                }
                SceUID srfd = sceIoOpen(sessions_path, PSP_O_RDONLY, 0777);
                if (srfd >= 0) {
                    SceOff ssz = sceIoLseek(srfd, 0, PSP_SEEK_END);
                    sceIoClose(srfd);
                    if (ssz > 0) out_result->sessions_count = (u32)(ssz / sizeof(RecSessionEntry));
                }
                snprintf(out_result->details, sizeof(out_result->details), "Tier 2 restored from backup gen %u [reason: %.70s]", (unsigned int)bman.generation_id, incoherence_reason);
                return GDIARY_OK;
            }
        }
    }

    /* Tier 3: Event Sourcing rebuild from journals */
    int has_any_journals = 0;
    SceUID dfd = sceIoDopen(jr);
    if (dfd >= 0) {
        SceIoDirent dent;
        while (sceIoDread(dfd, &dent) > 0) {
            if (strncmp(dent.d_name, "jrn_", 4) == 0) {
                has_any_journals = 1;
                break;
            }
        }
        sceIoDclose(dfd);
    }

    if (has_any_journals) {
        /* Initialize blank database and run consolidation to rebuild */
        do_clean_init(db, games_path, sessions_path, manifest_path, backup_manifest_path);
        ConsolidatorContext cctx;
        if (journal_consolidator_init(&cctx, db, jr) == GDIARY_OK) {
            journal_consolidator_run(&cctx);
            out_result->status = RECOVERY_TIER3_REBUILD;
            out_result->generation_id = cctx.current_generation;
            out_result->games_count = cctx.games_updated;
            out_result->sessions_count = cctx.sessions_consolidated;
            snprintf(out_result->details, sizeof(out_result->details), "Tier 3 rebuild from journals completed (Gen %u) [reason: %.55s]", (unsigned int)cctx.current_generation, incoherence_reason);
            return GDIARY_OK;
        }
    }

    /* Clean initialization */
    do_clean_init(db, games_path, sessions_path, manifest_path, backup_manifest_path);
    out_result->status = RECOVERY_CLEAN_INIT;
    out_result->generation_id = 1;
    snprintf(out_result->details, sizeof(out_result->details), "Clean database initialized [reason: %.80s]", incoherence_reason);
    return GDIARY_OK;
}
