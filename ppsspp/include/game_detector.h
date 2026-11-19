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
} DetectedGameInfo;

void game_detector_init(void);

/* Parse game metadata from SFO file path (default: disc0:/PSP_GAME/PARAM.SFO) */
int  game_detector_identify_from_file(const char *sfo_path, DetectedGameInfo *out_info);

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
