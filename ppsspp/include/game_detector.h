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
    int  is_homebrew;                      /* 1 if homebrew, 0 if disc0 */
    int  is_ambiguous;                     /* 1 if multiple distinct candidates matched */
    char active_module_name[32];           /* Correlated active PSP module name (e.g. "SDL App") */
    u32  active_module_text_size;          /* Active module text size */
} DetectedGameInfo;

void game_detector_init(void);

/* Parse game metadata from SFO file path (default: disc0:/PSP_GAME/PARAM.SFO) */
int  game_detector_identify_from_file(const char *sfo_path, DetectedGameInfo *out_info);

/* Parse game metadata from a PBP container file path */
int  game_detector_identify_from_pbp(const char *pbp_path, DetectedGameInfo *out_info);

/* Probe virtual mounts (umd0:, host0:, cwd, ms0:) to identify active PBP */
int  game_detector_probe_active_pbp(DetectedGameInfo *out_info);

/* Retrieve currently active main user module from PSP kernel */
int  game_detector_get_active_module(char *out_name, size_t max_len, u32 *out_text_addr, u32 *out_text_size);

/* Correlate PBP container's DATA.PSP with target module name */
int  game_detector_check_pbp_correlation(const char *pbp_path, const char *active_mod_name, u32 *out_elf_crc32);

/* Parity with GameDiary PSP (src/plugin/metadata_repository.c) */
int  game_detector_is_sony_region_prefix(const char *id);
void game_detector_generate_homebrew_id(const char *title, char *out_id, size_t max_len);

/* Parse game metadata directly from memory buffer (ideal for host unit tests) */
int  game_detector_identify_from_memory(const u8 *buf, size_t buf_size, DetectedGameInfo *out_info);

/* Normalize game ID (removes hyphens and spaces, uppercase) */
void game_detector_normalize_id(const char *raw_id, char *out_id, size_t max_len);

/* Calculate canonical 32-bit game UID hash from game_id */
u32  game_detector_calc_uid(const char *game_id);

/* Lightweight runtime game-switch probe fingerprint */
typedef struct {
    int  initialized;
    int  disc0_present;
    u32  sfo_crc32;
    int  has_module;
    char module_name[32];
    u32  text_addr;
    u32  text_size;
} GameProbeFingerprint;

/* Poll for runtime game change without unnecessary directory enumeration.
 * Returns:
 *   0  = unchanged (or fingerprint initialized for current game)
 *   1  = valid new game candidate populated in out_new_info
 *  <0  = transient error / not found / ambiguous (do not switch) */
int game_detector_poll_runtime_change(const DetectedGameInfo *current_info,
                                      GameProbeFingerprint *fp,
                                      DetectedGameInfo *out_new_info);

#ifdef __cplusplus
}
#endif

#endif /* _GAME_DETECTOR_H_ */
