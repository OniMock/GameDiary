#ifndef _GAME_DETECTOR_H_
#define _GAME_DETECTOR_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Game Detector & SFO Parser
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GAME_ID_MAX_LEN     16
#define GAME_TITLE_MAX_LEN  64
#define JOURNAL_PATH_MAX    256

typedef struct {
    char game_id[GAME_ID_MAX_LEN];         /* e.g. "ULUS10160" (normalized, no hyphens) */
    char raw_game_id[GAME_ID_MAX_LEN];     /* e.g. "ULUS-10160" */
    char game_title[GAME_TITLE_MAX_LEN];   /* e.g. "Grand Theft Auto: Vice City Stories" */
    char category[8];                      /* e.g. "UG" */
    u32  game_uid;                         /* 32-bit hash / UID */
    char journal_path[JOURNAL_PATH_MAX];   /* e.g. "ms0:/PSP/COMMON/GameDiary/journals/jrn_ULUS10160.dat" */
    int  is_identified;
    char found_pbp_path[JOURNAL_PATH_MAX]; /* Path where PBP was found (e.g. "umd0:/EBOOT.PBP") */
    u32  pbp_file_size;
    u32  icon0_offset;
    u32  icon0_size;
} DetectedGameInfo;

void game_detector_init(void);

/* Parse game metadata from SFO file path (default: disc0:/PSP_GAME/PARAM.SFO) */
int  game_detector_identify_from_file(const char *sfo_path, DetectedGameInfo *out_info);

/* Parse game metadata from a PBP container file path */
int  game_detector_identify_from_pbp(const char *pbp_path, DetectedGameInfo *out_info);

/* Probe virtual mounts (umd0:, host0:, cwd) to identify active PBP */
int  game_detector_probe_active_pbp(DetectedGameInfo *out_info);

/* Parity with GameDiary PSP (src/plugin/metadata_repository.c) */
int  game_detector_is_sony_region_prefix(const char *id);
void game_detector_generate_homebrew_id(const char *title, char *out_id, size_t max_len);

/* Parse game metadata directly from memory buffer (ideal for host unit tests) */
int  game_detector_identify_from_memory(const u8 *buf, size_t buf_size, DetectedGameInfo *out_info);

/* Normalize game ID (removes hyphens and spaces, uppercase) */
void game_detector_normalize_id(const char *raw_id, char *out_id, size_t max_len);

/* Calculate canonical 32-bit game UID hash from game_id */
u32  game_detector_calc_uid(const char *game_id);

#ifdef __cplusplus
}
#endif

#endif /* _GAME_DETECTOR_H_ */
