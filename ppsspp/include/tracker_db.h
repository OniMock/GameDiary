/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Per-Game Tracker Database Interface
 *
 *  Compatible with GameDiary PSP tracker.dat Schema v1
 * -------------------------------------------------------------
 */

#ifndef _PPSSPP_TRACKER_DB_H_
#define _PPSSPP_TRACKER_DB_H_

#include <psptypes.h>

#define TRACKER_GAME_ID_LEN  16
#define TRACKER_ENTRY_SIZE   16
#define TRACKER_DB_VERSION   1
#define TRACKER_MAGIC        0x4B415254 /* 'TRAK' in little-endian */

#define TRACKER_DB_DEFAULT_PATH "ms0:/PSP/COMMON/GameDiary/tracker.dat"

#pragma pack(push, 1)
typedef struct {
    char game_id[TRACKER_GAME_ID_LEN]; /* e.g. "ULUS10160\0..." */
} TrackerEntry;

typedef struct {
    u32 magic;       /* 0x4B415254 ('TRAK') */
    u32 version;     /* 1 */
    u32 entry_count; /* Number of blocked game entries */
    u32 reserved;    /* 0 */
} TrackerHeader;
#pragma pack(pop)

_Static_assert(sizeof(TrackerEntry) == TRACKER_ENTRY_SIZE, "TrackerEntry must stay 16 bytes");
_Static_assert(sizeof(TrackerHeader) == 16, "TrackerHeader must stay 16 bytes");

typedef enum {
    TRACKER_DB_STATE_ACTIVE    =  0, /* Read succeeded: game is NOT in blocklist (Tracking ON) */
    TRACKER_DB_STATE_BLOCKED   =  1, /* Read succeeded: game IS in blocklist (Tracking OFF) */
    TRACKER_DB_ERR_NOT_FOUND   = -1, /* File tracker.dat does not exist yet (Default ON canonical) */
    TRACKER_DB_ERR_IO          = -2, /* Low-level I/O failure (media busy, permission error) */
    TRACKER_DB_ERR_CORRUPT     = -3, /* Corrupt header, invalid magic/version, or misaligned file */
    TRACKER_DB_ERR_INVALID_ARG = -4  /* Invalid argument (NULL path or empty game_id) */
} TrackerDbStatus;

/**
 * @brief Set the path to tracker.dat (default: ms0:/PSP/COMMON/GameDiary/tracker.dat).
 */
void tracker_db_set_path(const char *tracker_dat_path);

/**
 * @brief Get the current path to tracker.dat.
 */
const char *tracker_db_get_path(void);

/**
 * @brief Strictly query the tracking state of a game from tracker.dat.
 *
 * @param game_id Game ID string to query.
 * @return TrackerDbStatus enum value (ACTIVE, BLOCKED, or strict negative error).
 */
TrackerDbStatus tracker_db_query(const char *game_id);

/**
 * @brief Add game_id to tracker.dat blocklist (turns tracking OFF).
 *
 * Idempotent: returns 0 if already blocked.
 * Creates file/header cleanly if file was absent (NOT_FOUND).
 * Strictly aborts without writing if file is corrupt or I/O fails.
 *
 * @param game_id Game ID to add.
 * @return 0 on success, negative error code on failure.
 */
int tracker_db_add(const char *game_id);

/**
 * @brief Remove game_id from tracker.dat blocklist (turns tracking ON).
 *
 * Idempotent: returns 0 if already absent or file does not exist.
 * Strictly aborts without modifying if file is corrupt or I/O fails.
 * Rewrites file atomically via .tmp and rename.
 *
 * @param game_id Game ID to remove.
 * @return 0 on success, negative error code on failure.
 */
int tracker_db_remove(const char *game_id);

/**
 * @brief Backward-compatible boolean helper.
 *
 * @return 1 if game_id is blocked, 0 otherwise (active or absent).
 */
int tracker_db_contains(const char *game_id);

#endif /* _PPSSPP_TRACKER_DB_H_ */
