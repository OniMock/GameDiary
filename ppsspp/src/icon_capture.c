/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Game Icon Capture Implementation
 * -------------------------------------------------------------
 */

#include "icon_capture.h"
#include "plugin_config.h"
#include "common/utils.h"
#include "common/models.h"
#include <pspkernel.h>
#include <stdio.h>
#include <string.h>

static const u8 PNG_MAGIC[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };

static int is_valid_png_file(const char *path) {
    if (!path) return 0;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;

    u8 header[8];
    int rd = sceIoRead(fd, header, 8);
    sceIoClose(fd);

    if (rd != 8) return 0;
    return (memcmp(header, PNG_MAGIC, 8) == 0);
}

int ppsspp_capture_icon(const char *game_id, u8 category, const char *icons_dir, const char *file_path) {
    if (!game_id || game_id[0] == '\0' || !icons_dir) {
        return -1;
    }

    /* Check if icon capture is enabled in user configuration (plugin.dat) */
    if (!plugin_config_get()->icon_enabled) {
        return 0;
    }

    /* Sanitize ID by stripping hyphens (e.g. ULUS-10160 -> ULUS10160) */
    char clean_id[32];
    size_t ci = 0;
    for (size_t i = 0; game_id[i] != '\0' && ci < sizeof(clean_id) - 1; i++) {
        if (game_id[i] != '-') {
            clean_id[ci++] = game_id[i];
        }
    }
    clean_id[ci] = '\0';

    char dest_path[256];
    snprintf(dest_path, sizeof(dest_path), "%s/%s.png", icons_dir, clean_id[0] != '\0' ? clean_id : game_id);

    /* 1. Check if valid PNG icon already exists: if so, skip capture */
    if (is_valid_png_file(dest_path)) {
        return 0;
    }

    /* Remove invalid or corrupt file if present */
    sceIoRemove(dest_path);

    /* Ensure icons directory exists */
    sceIoMkdir(icons_dir, 0777);

    int captured = 0;

    /* 2. Source 1: disc0:/PSP_GAME/ICON0.PNG for UMD/ISO */
    if (category == CAT_PSP || category == CAT_UNKNOWN || (file_path && strncmp(file_path, "disc0:", 6) == 0)) {
        if (utils_copy_file("disc0:/PSP_GAME/ICON0.PNG", dest_path) == 0) {
            if (is_valid_png_file(dest_path)) {
                captured = 1;
            } else {
                sceIoRemove(dest_path);
            }
        }
    }

    /* 3. Source 2: PBP embedded section or sidecar */
    if (!captured && file_path && file_path[0] != '\0') {
        int ext_res = utils_extract_pbp_icon(file_path, dest_path);
        if (ext_res == 0 && is_valid_png_file(dest_path)) {
            captured = 1;
        } else {
            sceIoRemove(dest_path);

            char sidecar_path[256];
            strncpy(sidecar_path, file_path, sizeof(sidecar_path) - 1);
            sidecar_path[sizeof(sidecar_path) - 1] = '\0';
            char *last_slash = strrchr(sidecar_path, '/');
            if (last_slash) {
                strcpy(last_slash + 1, "ICON0.PNG");
                if (utils_copy_file(sidecar_path, dest_path) == 0 && is_valid_png_file(dest_path)) {
                    captured = 1;
                } else {
                    sceIoRemove(dest_path);
                    strcpy(last_slash + 1, "icon0.png");
                    if (utils_copy_file(sidecar_path, dest_path) == 0 && is_valid_png_file(dest_path)) {
                        captured = 1;
                    } else {
                        sceIoRemove(dest_path);
                    }
                }
            }
        }
    }

    if (captured) {
        sceIoSync("ms0:", 0);
        return 0;
    }

    return -1;
}
