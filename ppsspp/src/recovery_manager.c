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

static int do_clean_init(const char *games_path, const char *sessions_path, const char *manifest_path) {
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
    int db_consistent = 0;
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
            u32 sess_crc = 0;
            int has_legit = 0;
            int chk = journal_consolidator_check_psp_additions(sessions_path, g_header.paired_sessions_crc, &sess_crc, &has_legit);

            if (chk != GDIARY_OK) {
                snprintf(incoherence_reason, sizeof(incoherence_reason), "check_psp_additions failed chk=%d paired_crc=0x%08X", chk, (unsigned int)g_header.paired_sessions_crc);
            } else if (sess_crc != g_header.paired_sessions_crc && !has_legit) {
                snprintf(incoherence_reason, sizeof(incoherence_reason), "desync: sess_crc=0x%08X paired_crc=0x%08X has_legit=0", (unsigned int)sess_crc, (unsigned int)g_header.paired_sessions_crc);
            } else {
                db_consistent = 1;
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
            }
        }
    }

    if (db_consistent) {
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
        char games_tmp[256], sessions_tmp[256];
        snprintf(games_tmp, sizeof(games_tmp), "%s/games.tmp", db);
        snprintf(sessions_tmp, sizeof(sessions_tmp), "%s/sessions.tmp", db);
        sceIoRemove(games_tmp);
        sceIoRemove(sessions_tmp);
        sceIoRemove(intent_path);
        sceIoRemove(restore_intent_path);
        sceIoRemove(games_restoring);
        sceIoRemove(sessions_restoring);

        out_result->status = RECOVERY_STABLE_GEN;
        out_result->generation_id = g_header.generation_id;
        out_result->games_count = g_header.num_entries;
        snprintf(out_result->details, sizeof(out_result->details), "Stable generation %u confirmed", (unsigned int)g_header.generation_id);
        return GDIARY_OK;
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
                snprintf(out_result->details, sizeof(out_result->details), "Tier 2 restored from backup gen %u [reason: %s]", (unsigned int)bman.generation_id, incoherence_reason);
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
        do_clean_init(games_path, sessions_path, manifest_path);
        ConsolidatorContext cctx;
        if (journal_consolidator_init(&cctx, db, jr) == GDIARY_OK) {
            journal_consolidator_run(&cctx);
            out_result->status = RECOVERY_TIER3_REBUILD;
            out_result->generation_id = cctx.current_generation;
            out_result->games_count = cctx.games_updated;
            out_result->sessions_count = cctx.sessions_consolidated;
            snprintf(out_result->details, sizeof(out_result->details), "Tier 3 rebuild from journals completed (Gen %u) [reason: %s]", (unsigned int)cctx.current_generation, incoherence_reason);
            return GDIARY_OK;
        }
    }

    /* Clean initialization */
    do_clean_init(games_path, sessions_path, manifest_path);
    out_result->status = RECOVERY_CLEAN_INIT;
    out_result->generation_id = 1;
    snprintf(out_result->details, sizeof(out_result->details), "Clean database initialized [reason: %s]", incoherence_reason);
    return GDIARY_OK;
}
