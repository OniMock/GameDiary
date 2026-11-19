/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Game Detector Implementation
 * -------------------------------------------------------------
 */

#include "game_detector.h"
#include "journal_serialization.h"
#include <string.h>
#include <stdio.h>
#include <ctype.h>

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

int game_detector_identify_from_file(const char *sfo_path, DetectedGameInfo *out_info) {
    if (!out_info) return GDIARY_ERR_INVALID_ARG;
    const char *path = sfo_path ? sfo_path : "disc0:/PSP_GAME/PARAM.SFO";

    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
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
