/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Game Detector Implementation
 * -------------------------------------------------------------
 */

#include "game_detector.h"
#include "journal_serialization.h"
#include "common/utils.h"
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <strings.h>

#ifndef TESTING
#include <pspiofilemgr.h>
#endif

void game_detector_init(void) {
    /* No dynamic allocations needed */
}

void game_detector_normalize_id(const char *raw_id, char *out_id, size_t max_len) {
    if (!out_id || max_len == 0) return;
    if (!raw_id) {
        strncpy(out_id, "UNKNOWN", max_len - 1);
        out_id[max_len - 1] = '\0';
        return;
    }
    size_t j = 0;
    for (size_t i = 0; raw_id[i] != '\0' && j < (max_len - 1); i++) {
        char c = raw_id[i];
        if (c != '-' && c != '_' && c != ' ' && c != '.') {
            out_id[j++] = (char)toupper((unsigned char)c);
        }
    }
    out_id[j] = '\0';
}

u32 game_detector_calc_uid(const char *game_id) {
    if (!game_id) return 0;
    return crc32_le(0, game_id, strlen(game_id));
}

int game_detector_is_sony_region_prefix(const char *id) {
    if (!id) return 0;
    return strncmp(id, "UC", 2) == 0 ||
           strncmp(id, "UL", 2) == 0 ||
           strncmp(id, "NP", 2) == 0;
}

void game_detector_generate_homebrew_id(const char *title, char *out_id, size_t max_len) {
    if (!out_id || max_len == 0) return;
    char normalized[128];
    int out = 0;
    const char *src = (title && title[0] != '\0') ? title : "Unknown Game";
    for (int i = 0; src[i] != '\0' && out < (int)sizeof(normalized) - 1; i++) {
        char c = src[i];
        if (c == ' ') continue;                      /* strip spaces */
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A')); /* to lowercase */
        normalized[out++] = c;
    }
    normalized[out] = '\0';

    u32 hash = hash_string(normalized);
    snprintf(out_id, max_len, "HBX%08X", (unsigned int)hash);
}

int game_detector_identify_from_memory(const u8 *buf, size_t buf_size, DetectedGameInfo *out_info) {
    if (!buf || buf_size < 20 || !out_info) {
        return GDIARY_ERR_INVALID_ARG;
    }

    memset(out_info, 0, sizeof(DetectedGameInfo));

    /* Check magic '\0PSF' */
    if (buf[0] != 0x00 || buf[1] != 'P' || buf[2] != 'S' || buf[3] != 'F') {
        return GDIARY_ERR_CORRUPT;
    }

    u32 key_ofs  = get_le32(&buf[8]);
    u32 data_ofs = get_le32(&buf[12]);
    u32 count    = get_le32(&buf[16]);

    if (key_ofs >= buf_size || data_ofs >= buf_size) {
        return GDIARY_ERR_CORRUPT;
    }

    int found_id = 0;
    int found_title = 0;

    for (u32 i = 0; i < count && (20 + i * 16 + 16) <= buf_size; i++) {
        const u8 *entry = &buf[20 + i * 16];
        u16 k_ofs = get_le16(&entry[0]);
        u32 d_len = get_le32(&entry[4]);
        u32 d_ofs = get_le32(&entry[12]);

        if ((key_ofs + k_ofs) >= buf_size || (data_ofs + d_ofs) >= buf_size) {
            continue;
        }

        const char *key_str = (const char *)&buf[key_ofs + k_ofs];

        if (strcmp(key_str, "DISC_ID") == 0) {
            size_t copy_len = (d_len < (sizeof(out_info->raw_game_id) - 1)) ?
                               d_len : (sizeof(out_info->raw_game_id) - 1);
            if ((data_ofs + d_ofs + copy_len) <= buf_size) {
                memcpy(out_info->raw_game_id, &buf[data_ofs + d_ofs], copy_len);
                out_info->raw_game_id[copy_len] = '\0';
                found_id = 1;
            }
        } else if (strcmp(key_str, "TITLE") == 0) {
            size_t copy_len = (d_len < (sizeof(out_info->game_title) - 1)) ?
                               d_len : (sizeof(out_info->game_title) - 1);
            if ((data_ofs + d_ofs + copy_len) <= buf_size) {
                memcpy(out_info->game_title, &buf[data_ofs + d_ofs], copy_len);
                out_info->game_title[copy_len] = '\0';
                found_title = 1;
            }
        } else if (strcmp(key_str, "CATEGORY") == 0) {
            size_t copy_len = (d_len < (sizeof(out_info->category) - 1)) ?
                               d_len : (sizeof(out_info->category) - 1);
            if ((data_ofs + d_ofs + copy_len) <= buf_size) {
                memcpy(out_info->category, &buf[data_ofs + d_ofs], copy_len);
                out_info->category[copy_len] = '\0';
            }
        }
    }

    if (found_id) {
        game_detector_normalize_id(out_info->raw_game_id, out_info->game_id, sizeof(out_info->game_id));
        out_info->is_identified = 1;
    } else {
        strncpy(out_info->game_id, "UNKNOWN00000", sizeof(out_info->game_id) - 1);
        strncpy(out_info->raw_game_id, "UNKNOWN-00000", sizeof(out_info->raw_game_id) - 1);
        out_info->is_identified = 0;
    }

    if (!found_title) {
        strncpy(out_info->game_title, "Unknown Game", sizeof(out_info->game_title) - 1);
    }

    out_info->game_uid = game_detector_calc_uid(out_info->game_id);
    snprintf(out_info->journal_path, sizeof(out_info->journal_path),
             "ms0:/PSP/COMMON/GameDiary/db/journals/jrn_%s.dat", out_info->game_id);

    return GDIARY_OK;
}

int game_detector_identify_from_pbp(const char *pbp_path, DetectedGameInfo *out_info) {
    if (!pbp_path || !out_info) return GDIARY_ERR_INVALID_ARG;

    SceUID fd = sceIoOpen(pbp_path, PSP_O_RDONLY, 0777);
    if (fd < 0) return GDIARY_ERR_NOT_FOUND;

    u8 header[40];
    int rd = sceIoRead(fd, header, 40);
    if (rd != 40) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    /* Check magic '\0PBP' */
    if (header[0] != 0x00 || header[1] != 'P' || header[2] != 'B' || header[3] != 'P') {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    u32 version = get_le32(&header[4]);
    if (version != 0x00010000) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    u32 sfo_ofs   = get_le32(&header[8]);
    u32 icon0_ofs = get_le32(&header[12]);
    u32 icon1_ofs = get_le32(&header[16]);

    if (sfo_ofs < 40 || icon0_ofs < sfo_ofs) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    u32 sfo_len = icon0_ofs - sfo_ofs;
    if (sfo_len < 20 || sfo_len > 65536) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    if (sceIoLseek(fd, sfo_ofs, PSP_SEEK_SET) < 0) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    u8 sfo_buf[4096];
    size_t to_read = (sfo_len < sizeof(sfo_buf)) ? sfo_len : sizeof(sfo_buf);
    rd = sceIoRead(fd, sfo_buf, to_read);
    sceIoClose(fd);

    if (rd < 20) {
        return GDIARY_ERR_CORRUPT;
    }

    int res = game_detector_identify_from_memory(sfo_buf, (size_t)rd, out_info);
    if (res != GDIARY_OK) {
        return res;
    }

    /* Parity with GameDiary PSP (src/plugin/metadata_repository.c):
     * If SFO has no DISC_ID, or if DISC_ID has a Sony commercial prefix (UC*, UL*, NP*),
     * reject it (LocoRoco spoofing) and derive canonical HBX hash from TITLE!
     */
    if (game_detector_is_sony_region_prefix(out_info->raw_game_id) || out_info->raw_game_id[0] == '\0' ||
        strcmp(out_info->raw_game_id, "UNKNOWN-00000") == 0) {
        game_detector_generate_homebrew_id(out_info->game_title, out_info->game_id, sizeof(out_info->game_id));
        out_info->game_uid = game_detector_calc_uid(out_info->game_id);
        snprintf(out_info->journal_path, sizeof(out_info->journal_path),
                 "ms0:/PSP/COMMON/GameDiary/db/journals/jrn_%s.dat", out_info->game_id);
        out_info->is_identified = 1;
    }

    /* Record PBP details */
    strncpy(out_info->found_pbp_path, pbp_path, sizeof(out_info->found_pbp_path) - 1);
    out_info->found_pbp_path[sizeof(out_info->found_pbp_path) - 1] = '\0';
    out_info->icon0_offset = icon0_ofs;
    out_info->icon0_size = (icon1_ofs >= icon0_ofs) ? (icon1_ofs - icon0_ofs) : 0;
    out_info->is_homebrew = 1;

    return GDIARY_OK;
}

int game_detector_get_active_module(char *out_name, size_t max_len, u32 *out_text_addr, u32 *out_text_size) {
    if (!out_name || max_len == 0) return GDIARY_ERR_INVALID_ARG;
    out_name[0] = '\0';
    if (out_text_addr) *out_text_addr = 0;
    if (out_text_size) *out_text_size = 0;

    SceUID mod_ids[16];
    int mod_count = 0;
    int res = sceKernelGetModuleIdList(mod_ids, sizeof(mod_ids), &mod_count);
    if (res < 0 || mod_count <= 0) {
        return GDIARY_ERR_NOT_FOUND;
    }

    u32 max_size = 0;
    int found_idx = -1;
    SceKernelModuleInfo best_info;
    memset(&best_info, 0, sizeof(best_info));

    for (int i = 0; i < mod_count && i < 16; i++) {
        SceKernelModuleInfo minfo;
        memset(&minfo, 0, sizeof(minfo));
        minfo.size = sizeof(minfo);
        if (sceKernelQueryModuleInfo(mod_ids[i], &minfo) == 0) {
            /* Skip self-plugin and known kernel/system modules */
            if (strcmp(minfo.name, "GameDiaryPPSSPP") == 0 ||
                strcmp(minfo.name, "GameDiary") == 0 ||
                strncmp(minfo.name, "sce", 3) == 0) {
                continue;
            }

            /* Main user game module is in user space (>= 0x08800000) and has text code */
            if (minfo.text_size > max_size) {
                max_size = minfo.text_size;
                found_idx = i;
                memcpy(&best_info, &minfo, sizeof(best_info));
            }
        }
    }

    if (found_idx >= 0) {
        strncpy(out_name, best_info.name, max_len - 1);
        out_name[max_len - 1] = '\0';
        if (out_text_addr) *out_text_addr = best_info.text_addr;
        if (out_text_size) *out_text_size = best_info.text_size;
        return GDIARY_OK;
    }

    return GDIARY_ERR_NOT_FOUND;
}

int game_detector_check_pbp_correlation(const char *pbp_path, const char *active_mod_name, u32 *out_elf_crc32) {
    if (out_elf_crc32) *out_elf_crc32 = 0;
    if (!pbp_path) return GDIARY_ERR_INVALID_ARG;

    SceUID fd = sceIoOpen(pbp_path, PSP_O_RDONLY, 0777);
    if (fd < 0) return GDIARY_ERR_NOT_FOUND;

    u8 header[40];
    if (sceIoRead(fd, header, 40) != 40) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    if (header[0] != 0x00 || header[1] != 'P' || header[2] != 'B' || header[3] != 'P') {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    u32 elf_ofs  = get_le32(&header[32]);
    u32 psar_ofs = get_le32(&header[36]);

    if (elf_ofs < 40 || psar_ofs <= elf_ofs) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    u32 elf_size = psar_ofs - elf_ofs;
    if (sceIoLseek(fd, elf_ofs, PSP_SEEK_SET) < 0) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    /* Read first 1KB of ELF for magic and sample CRC32 */
    u8 sample_buf[1024];
    int sample_rd = sceIoRead(fd, sample_buf, sizeof(sample_buf));
    if (sample_rd < 4) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    /* Valid PSP executables start with \x7fELF (pure ELF) or ~PSP (packed PRX) or \0PBP */
    int valid_elf_magic = (memcmp(sample_buf, "\x7f" "ELF", 4) == 0 ||
                           memcmp(sample_buf, "~PSP", 4) == 0 ||
                           memcmp(sample_buf, "\0PBP", 4) == 0);
    if (!valid_elf_magic) {
        sceIoClose(fd);
        return GDIARY_ERR_CORRUPT;
    }

    if (out_elf_crc32) {
        *out_elf_crc32 = crc32_le(0, sample_buf, (size_t)sample_rd);
    }

    /* If no active module name to correlate, return GDIARY_OK (ELF is valid) */
    if (!active_mod_name || active_mod_name[0] == '\0') {
        sceIoClose(fd);
        return GDIARY_OK;
    }

    /* Search for module name in DATA.PSP (chunks of 4096 bytes with 64-byte overlap) */
    size_t name_len = strlen(active_mod_name);
    if (name_len > 27) name_len = 27;

    sceIoLseek(fd, elf_ofs, PSP_SEEK_SET);
    static u8 s_chunk[16384];
    u32 total_scanned = 0;
    u32 max_scan = (elf_size < (8 * 1024 * 1024)) ? elf_size : (8 * 1024 * 1024);
    int matched = 0;

    while (total_scanned < max_scan) {
        u32 to_read = (max_scan - total_scanned > sizeof(s_chunk)) ? sizeof(s_chunk) : (max_scan - total_scanned);
        int bytes = sceIoRead(fd, s_chunk, to_read);
        if (bytes <= 0) break;

        for (int i = 0; i <= (int)(bytes - name_len); i++) {
            if (memcmp(&s_chunk[i], active_mod_name, name_len) == 0 &&
                (i + (int)name_len >= bytes || s_chunk[i + name_len] == '\0')) {
                matched = 1;
                break;
            }
        }
        if (matched) break;

        total_scanned += bytes;
        if (total_scanned < max_scan && bytes > 64) {
            total_scanned -= 64;
            sceIoLseek(fd, elf_ofs + total_scanned, PSP_SEEK_SET);
        }
    }

    sceIoClose(fd);
    return matched ? GDIARY_OK : GDIARY_ERR_NOT_FOUND;
}

#define MAX_PBP_CANDIDATES 16

typedef struct {
    char path[256];
    u32  file_size;
    u32  elf_sample_crc32;
    int  has_exact_module_match;
    int  is_eboot;
    DetectedGameInfo info;
} PbpCandidate;

static int is_candidate_already_added(const PbpCandidate *cands, int count, const char *path) {
    for (int i = 0; i < count; i++) {
        if (strcmp(cands[i].path, path) == 0) return 1;
    }
    return 0;
}

static void add_pbp_candidate(PbpCandidate *cands, int *count, const char *path, const char *active_mod) {
    if (*count >= MAX_PBP_CANDIDATES) return;
    if (is_candidate_already_added(cands, *count, path)) return;

    SceIoStat stat;
    memset(&stat, 0, sizeof(stat));
    if (sceIoGetstat(path, &stat) < 0 || stat.st_size < 40) return;

    DetectedGameInfo cand_info;
    if (game_detector_identify_from_pbp(path, &cand_info) != GDIARY_OK || !cand_info.is_identified) {
        return;
    }

    u32 sample_crc = 0;
    int corr_res = game_detector_check_pbp_correlation(path, active_mod, &sample_crc);

    PbpCandidate *c = &cands[*count];
    strncpy(c->path, path, sizeof(c->path) - 1);
    c->path[sizeof(c->path) - 1] = '\0';
    c->file_size = (u32)stat.st_size;
    c->elf_sample_crc32 = sample_crc;
    c->has_exact_module_match = (corr_res == GDIARY_OK && active_mod && active_mod[0] != '\0');
    c->is_eboot = (strstr(path, "EBOOT.PBP") != NULL || strstr(path, "eboot.pbp") != NULL);
    memcpy(&c->info, &cand_info, sizeof(DetectedGameInfo));
    c->info.pbp_file_size = c->file_size;

    (*count)++;
}

int game_detector_probe_active_pbp(DetectedGameInfo *out_info) {
    if (!out_info) return GDIARY_ERR_INVALID_ARG;

    /* 1. Identify active user module in memory */
    char active_mod[32];
    u32 act_addr = 0;
    u32 act_size = 0;
    int has_module = (game_detector_get_active_module(active_mod, sizeof(active_mod), &act_addr, &act_size) == GDIARY_OK);

    /* 2. Self-exclusion: If active module is GameDiary itself, bypass */
    if (has_module && (strcmp(active_mod, "GameDiaryPPSSPP") == 0 || strcmp(active_mod, "GameDiary") == 0)) {
        return GDIARY_ERR_NOT_FOUND;
    }

    PbpCandidate candidates[MAX_PBP_CANDIDATES];
    int cand_count = 0;

    /* 3. Probe conventional candidates */
    static const char *EXPLICIT_PATHS[] = {
        "umd0:/EBOOT.PBP",   /* PPSSPP 1.20.4 external homebrew mount */
        "host0:/EBOOT.PBP",  /* PPSSPP upstream external homebrew mount */
        "EBOOT.PBP",         /* Current working directory */
        NULL
    };

    for (int i = 0; EXPLICIT_PATHS[i] != NULL; i++) {
        add_pbp_candidate(candidates, &cand_count, EXPLICIT_PATHS[i], has_module ? active_mod : NULL);
    }

    /* 4. Directory enumeration */
    static const char *DIR_CANDIDATES[] = {
        "umd0:/",
        "host0:/",
        "",
        "ms0:/PSP/GAME/",
        "ms0:/PSP/APP/",
        NULL
    };

    for (int d = 0; DIR_CANDIDATES[d] != NULL; d++) {
        const char *dir_path = DIR_CANDIDATES[d];
        SceUID dfd = sceIoDopen(dir_path);
        if (dfd < 0) continue;

        SceIoDirent entry;
        memset(&entry, 0, sizeof(entry));
        while (sceIoDread(dfd, &entry) > 0) {
            size_t name_len = strlen(entry.d_name);
            if (name_len > 4 && strcasecmp(&entry.d_name[name_len - 4], ".pbp") == 0) {
                char full_pbp[256];
                if (dir_path[0] != '\0') {
                    snprintf(full_pbp, sizeof(full_pbp), "%s%s", dir_path, entry.d_name);
                } else {
                    snprintf(full_pbp, sizeof(full_pbp), "%s", entry.d_name);
                }
                add_pbp_candidate(candidates, &cand_count, full_pbp, has_module ? active_mod : NULL);
            } else if ((strcmp(dir_path, "ms0:/PSP/GAME/") == 0 || strcmp(dir_path, "ms0:/PSP/APP/") == 0) && entry.d_name[0] != '.') {
                /* Check EBOOT.PBP in subdirectories of ms0:/PSP/GAME/ or ms0:/PSP/APP/ */
                char sub_eboot[512];
                snprintf(sub_eboot, sizeof(sub_eboot), "%s%s/EBOOT.PBP", dir_path, entry.d_name);
                add_pbp_candidate(candidates, &cand_count, sub_eboot, has_module ? active_mod : NULL);
            }
            memset(&entry, 0, sizeof(entry));
        }
        sceIoDclose(dfd);
    }

    /* 5. Deterministic Selection & Ambiguity Resolution */
    if (cand_count == 0) {
        /* Fallback: bare ELF without PBP container if active module exists */
        if (has_module && active_mod[0] != '\0') {
            memset(out_info, 0, sizeof(DetectedGameInfo));
            strncpy(out_info->game_title, active_mod, sizeof(out_info->game_title) - 1);
            strncpy(out_info->raw_game_id, "UNKNOWN-00000", sizeof(out_info->raw_game_id) - 1);
            game_detector_generate_homebrew_id(active_mod, out_info->game_id, sizeof(out_info->game_id));
            out_info->game_uid = game_detector_calc_uid(out_info->game_id);
            strncpy(out_info->category, "MG", sizeof(out_info->category) - 1);
            out_info->is_homebrew = 1;
            out_info->is_identified = 1;
            strncpy(out_info->active_module_name, active_mod, sizeof(out_info->active_module_name) - 1);
            out_info->active_module_text_size = act_size;
            snprintf(out_info->journal_path, sizeof(out_info->journal_path),
                     "ms0:/PSP/COMMON/GameDiary/db/journals/jrn_%s.dat", out_info->game_id);
            return GDIARY_OK;
        }
        return GDIARY_ERR_NOT_FOUND;
    }

    int selected_idx = 0;

    if (cand_count > 1) {
        /* Check how many candidates matched active module */
        int match_indices[MAX_PBP_CANDIDATES];
        int match_count = 0;
        for (int i = 0; i < cand_count; i++) {
            if (candidates[i].has_exact_module_match) {
                match_indices[match_count++] = i;
            }
        }

        int pool_indices[MAX_PBP_CANDIDATES];
        int pool_count = 0;

        if (match_count == 1) {
            /* Exactly one PBP matched the active running module ELF */
            selected_idx = match_indices[0];
            pool_count = 1;
            pool_indices[0] = selected_idx;
        } else if (match_count > 1) {
            /* Multiple candidates matched active module */
            pool_count = match_count;
            for (int i = 0; i < match_count; i++) pool_indices[i] = match_indices[i];
        } else {
            /* No candidate explicitly matched active module */
            pool_count = cand_count;
            for (int i = 0; i < cand_count; i++) pool_indices[i] = i;
        }

        if (pool_count > 1) {
            /* Check if ALL candidates in pool are genuinely identical (same binary AND same metadata) */
            int all_identical = 1;
            PbpCandidate *first = &candidates[pool_indices[0]];
            for (int i = 1; i < pool_count; i++) {
                PbpCandidate *other = &candidates[pool_indices[i]];
                if (first->file_size != other->file_size ||
                    first->elf_sample_crc32 != other->elf_sample_crc32 ||
                    strcmp(first->info.game_id, other->info.game_id) != 0 ||
                    strcmp(first->info.game_title, other->info.game_title) != 0 ||
                    strcmp(first->info.category, other->info.category) != 0 ||
                    first->info.game_uid != other->info.game_uid) {
                    all_identical = 0;
                    break;
                }
            }

            if (all_identical) {
                /* All candidates represent the exact same game!
                 * Prefer ms0:/PSP/GAME/... if present (canonical storage path),
                 * otherwise prefer EBOOT.PBP on umd0:/host0: */
                selected_idx = pool_indices[0];
                for (int i = 0; i < pool_count; i++) {
                    if (strncmp(candidates[pool_indices[i]].path, "ms0:", 4) == 0) {
                        selected_idx = pool_indices[i];
                        break;
                    }
                }
                if (strncmp(candidates[selected_idx].path, "ms0:", 4) != 0) {
                    for (int i = 0; i < pool_count; i++) {
                        if (candidates[pool_indices[i]].is_eboot) {
                            selected_idx = pool_indices[i];
                            break;
                        }
                    }
                }
            } else {
                /* Multiple distinct candidates! Genuine ambiguity that CANNOT be resolved safely.
                 * Do NOT arbitrarily pick a winner. Mark ambiguous and abort identification. */
                memset(out_info, 0, sizeof(DetectedGameInfo));
                out_info->is_ambiguous = 1;
                out_info->is_identified = 0;
                out_info->is_homebrew = 1;
                if (has_module) {
                    strncpy(out_info->active_module_name, active_mod, sizeof(out_info->active_module_name) - 1);
                    out_info->active_module_text_size = act_size;
                }
                return GDIARY_OK;
            }
        }
    }

    PbpCandidate *winner = &candidates[selected_idx];
    memcpy(out_info, &winner->info, sizeof(DetectedGameInfo));
    out_info->is_homebrew = 1;
    out_info->is_identified = 1;
    out_info->is_ambiguous = 0;
    if (has_module) {
        strncpy(out_info->active_module_name, active_mod, sizeof(out_info->active_module_name) - 1);
        out_info->active_module_text_size = act_size;
    }

    return GDIARY_OK;
}

int game_detector_identify_from_file(const char *sfo_path, DetectedGameInfo *out_info) {
    if (!out_info) return GDIARY_ERR_INVALID_ARG;
    const char *path = sfo_path ? sfo_path : "disc0:/PSP_GAME/PARAM.SFO";

    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        /* If caller passed default NULL (disc0), attempt active PBP probe for Homebrew */
        if (!sfo_path) {
            int pbp_res = game_detector_probe_active_pbp(out_info);
            if (pbp_res == GDIARY_OK && (out_info->is_identified || out_info->is_ambiguous)) {
                return GDIARY_OK;
            }
        }

        memset(out_info, 0, sizeof(DetectedGameInfo));
        strncpy(out_info->game_id, "UNKNOWN00000", sizeof(out_info->game_id) - 1);
        strncpy(out_info->raw_game_id, "UNKNOWN-00000", sizeof(out_info->raw_game_id) - 1);
        strncpy(out_info->game_title, "Unknown Title", sizeof(out_info->game_title) - 1);
        out_info->game_uid = game_detector_calc_uid(out_info->game_id);
        snprintf(out_info->journal_path, sizeof(out_info->journal_path),
                 "ms0:/PSP/COMMON/GameDiary/db/journals/jrn_%s.dat", out_info->game_id);
        out_info->is_identified = 0;
        return GDIARY_ERR_NOT_FOUND;
    }

    u8 header_buf[4096];
    int bytes_read = sceIoRead(fd, header_buf, sizeof(header_buf));
    sceIoClose(fd);

    if (bytes_read < 20) {
        return GDIARY_ERR_CORRUPT;
    }

    int res = game_detector_identify_from_memory(header_buf, (size_t)bytes_read, out_info);
    if (res == GDIARY_OK) {
        out_info->is_homebrew = 0;
    }
    return res;
}

int game_detector_poll_runtime_change(const DetectedGameInfo *current_info,
                                      GameProbeFingerprint *fp,
                                      DetectedGameInfo *out_new_info) {
    if (!fp || !out_new_info) return GDIARY_ERR_INVALID_ARG;
    memset(out_new_info, 0, sizeof(DetectedGameInfo));

    /* 1. Fast path: check UMD/ISO PARAM.SFO */
    SceUID fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        u8 sfo_buf[4096];
        int bytes_read = sceIoRead(fd, sfo_buf, sizeof(sfo_buf));
        sceIoClose(fd);

        if (bytes_read < 20) {
            return GDIARY_ERR_CORRUPT;
        }

        u32 crc = crc32_le(0, sfo_buf, (size_t)bytes_read);
        if (fp->initialized && fp->disc0_present && crc == fp->sfo_crc32 &&
            current_info && current_info->is_identified && !current_info->is_homebrew) {
            return 0; /* Unchanged */
        }

        int res = game_detector_identify_from_memory(sfo_buf, (size_t)bytes_read, out_new_info);
        if (res != GDIARY_OK || !out_new_info->is_identified) {
            return (res != GDIARY_OK) ? res : GDIARY_ERR_NOT_FOUND;
        }
        out_new_info->is_homebrew = 0;

        if (!fp->initialized && current_info && current_info->is_identified &&
            strcmp(out_new_info->game_id, current_info->game_id) == 0) {
            fp->initialized = 1;
            fp->disc0_present = 1;
            fp->sfo_crc32 = crc;
            fp->has_module = 0;
            return 0;
        }

        if (current_info && current_info->is_identified &&
            strcmp(out_new_info->game_id, current_info->game_id) == 0) {
            fp->initialized = 1;
            fp->disc0_present = 1;
            fp->sfo_crc32 = crc;
            return 0;
        }

        return 1; /* Valid new UMD/ISO candidate */
    }

    /* 2. Homebrew path: monitor active module in RAM before any directory scan */
    char mod_name[32];
    memset(mod_name, 0, sizeof(mod_name));
    u32 text_addr = 0;
    u32 text_size = 0;
    int has_mod = (game_detector_get_active_module(mod_name, sizeof(mod_name), &text_addr, &text_size) == GDIARY_OK);

    if (!has_mod || strcmp(mod_name, "GameDiaryPPSSPP") == 0 || strcmp(mod_name, "GameDiary") == 0) {
        return GDIARY_ERR_NOT_FOUND;
    }

    if (fp->initialized && !fp->disc0_present && fp->has_module &&
        strcmp(fp->module_name, mod_name) == 0 &&
        fp->text_addr == text_addr && fp->text_size == text_size &&
        current_info && current_info->is_identified) {
        return 0; /* Module unchanged in RAM: skip PBP directory scan */
    }

    int pbp_res = game_detector_probe_active_pbp(out_new_info);
    if (pbp_res != GDIARY_OK || out_new_info->is_ambiguous || !out_new_info->is_identified) {
        return GDIARY_ERR_NOT_FOUND;
    }

    if (current_info && current_info->is_identified &&
        strcmp(out_new_info->game_id, current_info->game_id) == 0) {
        fp->initialized = 1;
        fp->disc0_present = 0;
        fp->sfo_crc32 = 0;
        fp->has_module = 1;
        strncpy(fp->module_name, mod_name, sizeof(fp->module_name) - 1);
        fp->module_name[sizeof(fp->module_name) - 1] = '\0';
        fp->text_addr = text_addr;
        fp->text_size = text_size;
        return 0;
    }

    return 1; /* Valid new Homebrew candidate */
}
