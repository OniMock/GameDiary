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

    return GDIARY_OK;
}

int game_detector_probe_active_pbp(DetectedGameInfo *out_info) {
    if (!out_info) return GDIARY_ERR_INVALID_ARG;

    /* 1. Try explicit conventional candidate paths */
    static const char *CANDIDATE_PATHS[] = {
        "umd0:/EBOOT.PBP",   /* PPSSPP 1.20.4 external homebrew mount */
        "host0:/EBOOT.PBP",  /* PPSSPP upstream external homebrew mount */
        "EBOOT.PBP",         /* Current working directory (cwd) */
        NULL
    };

    for (int i = 0; CANDIDATE_PATHS[i] != NULL; i++) {
        const char *cand = CANDIDATE_PATHS[i];
        SceIoStat stat;
        memset(&stat, 0, sizeof(stat));
        if (sceIoGetstat(cand, &stat) >= 0) {
            if (game_detector_identify_from_pbp(cand, out_info) == GDIARY_OK && out_info->is_identified) {
                out_info->pbp_file_size = (u32)stat.st_size;
                return GDIARY_OK;
            }
        }
    }

    /* 2. Directory enumeration fallback if named differently (e.g. game.pbp, prince.pbp) */
    static const char *DIR_CANDIDATES[] = {
        "umd0:/",
        "host0:/",
        "",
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
            if (name_len > 4) {
                const char *ext = &entry.d_name[name_len - 4];
                if (strcasecmp(ext, ".pbp") == 0) {
                    char full_pbp[256];
                    if (dir_path[0] != '\0') {
                        snprintf(full_pbp, sizeof(full_pbp), "%s%s", dir_path, entry.d_name);
                    } else {
                        snprintf(full_pbp, sizeof(full_pbp), "%s", entry.d_name);
                    }

                    if (game_detector_identify_from_pbp(full_pbp, out_info) == GDIARY_OK && out_info->is_identified) {
                        out_info->pbp_file_size = (u32)entry.d_stat.st_size;
                        sceIoDclose(dfd);
                        return GDIARY_OK;
                    }
                }
            }
            memset(&entry, 0, sizeof(entry));
        }
        sceIoDclose(dfd);
    }

    return GDIARY_ERR_NOT_FOUND;
}

int game_detector_identify_from_file(const char *sfo_path, DetectedGameInfo *out_info) {
    if (!out_info) return GDIARY_ERR_INVALID_ARG;
    const char *path = sfo_path ? sfo_path : "disc0:/PSP_GAME/PARAM.SFO";

    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        /* If caller passed default NULL (disc0), attempt active PBP probe for Homebrew */
        if (!sfo_path) {
            int pbp_res = game_detector_probe_active_pbp(out_info);
            if (pbp_res == GDIARY_OK && out_info->is_identified) {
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

    return game_detector_identify_from_memory(header_buf, (size_t)bytes_read, out_info);
}
