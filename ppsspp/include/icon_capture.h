#ifndef _PPSSPP_ICON_CAPTURE_H_
#define _PPSSPP_ICON_CAPTURE_H_

#include <psptypes.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Attempts to capture game ICON0.PNG for the given game.
 *
 * Checks if a valid icon already exists (valid PNG magic 8-byte header).
 * If valid, skips extraction.
 * Sources in order:
 *  - disc0:/PSP_GAME/ICON0.PNG (UMD/ISO)
 *  - EBOOT.PBP ICON0 section (if file_path provided)
 *  - Sidecar ICON0.PNG / icon0.png
 *
 * Verifies PNG magic on destination after extraction.
 * Avoids crashing on missing or inaccessible files.
 *
 * @param game_id The game ID string (e.g. "ULUS10160" or "ULUS-10160").
 * @param category Game category (e.g. CAT_PSP, CAT_HOMEBREW, CAT_PS1).
 * @param icons_dir Directory where icons are stored (e.g. "ms0:/PSP/COMMON/GameDiary/icons").
 * @param file_path Optional path to executable (e.g. "disc0:/PSP_GAME/SYSDIR/BOOT.BIN" or PBP path).
 * @return 0 on success (or already present and valid), negative on error.
 */
int ppsspp_capture_icon(const char *game_id, u8 category, const char *icons_dir, const char *file_path);

#ifdef __cplusplus
}
#endif

#endif /* _PPSSPP_ICON_CAPTURE_H_ */
