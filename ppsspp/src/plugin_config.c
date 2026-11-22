/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Plugin Configuration Implementation
 *
 *  Compatible with GameDiary PSP plugin.dat Schema v1-v4
 * -------------------------------------------------------------
 */

#include "plugin_config.h"
#include "common/models.h"
#include <pspkernel.h>
#include <string.h>
#include <stdio.h>

static PluginConfigRuntime g_config = { 0, 1, 1, 1, 1, 1, 1 };

static int is_supported_version(u32 version) {
    return version == PLUGIN_CONFIG_VERSION_V1 ||
           version == PLUGIN_CONFIG_VERSION_V2 ||
           version == PLUGIN_CONFIG_VERSION_V3 ||
           version == PLUGIN_CONFIG_VERSION;
}

static u8 clamp_flag(u8 value, u8 fallback) {
    return (value <= 1) ? value : fallback;
}

static void apply_defaults(void) {
    /* Safe defaults: hotkey off, icons on, capture all categories on */
    g_config.hotkey_enabled   = 0;
    g_config.icon_enabled     = 1;
    g_config.capture_psp      = 1;
    g_config.capture_ps1      = 1;
    g_config.capture_homebrew = 1;
    g_config.capture_psp_app  = 1;
    g_config.capture_unknown  = 1;
}

static int read_config_file(const char *path, PluginConfigFile *out) {
    if (!path || !out) return -1;

    SceUID fd = -1;
    for (int retry = 0; retry < 3; retry++) {
        fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
        if (fd >= 0) break;
        sceKernelDelayThread(5000); /* 5ms retry if host filesystem is temporarily busy */
    }
    if (fd < 0) {
        return -1;
    }

    PluginConfigFile tmp;
    memset(&tmp, 0, sizeof(tmp));
    int bytes = sceIoRead(fd, &tmp, sizeof(tmp));

    /* Check if file has unexpected extra bytes beyond 32 */
    u8 extra_byte = 0;
    int extra_read = sceIoRead(fd, &extra_byte, 1);
    sceIoClose(fd);

    if (bytes != (int)sizeof(PluginConfigFile) || extra_read > 0) {
        return -2;
    }

    *out = tmp;
    return 0;
}

static void apply_file_to_runtime(const PluginConfigFile *file) {
    g_config.hotkey_enabled = clamp_flag(file->hotkey_enabled, 0);

    /* v1 has no icon field — always enabled. v2+ reads icon_enabled. */
    if (file->version >= PLUGIN_CONFIG_VERSION_V2) {
        g_config.icon_enabled = clamp_flag(file->icon_enabled, 1);
    } else {
        g_config.icon_enabled = 1;
    }

    /* v1/v2 have no capture fields — always enabled. v3+ reads the four type flags. */
    if (file->version >= PLUGIN_CONFIG_VERSION_V3) {
        g_config.capture_psp      = clamp_flag(file->capture_psp, 1);
        g_config.capture_ps1      = clamp_flag(file->capture_ps1, 1);
        g_config.capture_homebrew = clamp_flag(file->capture_homebrew, 1);
        g_config.capture_psp_app  = clamp_flag(file->capture_psp_app, 1);
    } else {
        g_config.capture_psp      = 1;
        g_config.capture_ps1      = 1;
        g_config.capture_homebrew = 1;
        g_config.capture_psp_app  = 1;
    }

    /* v1-v3 have no unknown field — always enabled. v4+ reads capture_unknown. */
    if (file->version >= PLUGIN_CONFIG_VERSION) {
        g_config.capture_unknown  = clamp_flag(file->capture_unknown, 1);
    } else {
        g_config.capture_unknown  = 1;
    }
}

void plugin_config_init_with_path(const char *path) {
    apply_defaults();

    const char *target_path = path ? path : PLUGIN_CONFIG_DEFAULT_PATH;
    PluginConfigFile file;
    if (read_config_file(target_path, &file) != 0) {
        return;
    }

    if (!is_supported_version(file.version)) {
        return;
    }

    apply_file_to_runtime(&file);
}

void plugin_config_init(void) {
    plugin_config_init_with_path(NULL);
}

const PluginConfigRuntime *plugin_config_get(void) {
    return &g_config;
}

int plugin_config_should_capture_category(u8 category, int is_psp_app) {
    if (is_psp_app) {
        return g_config.capture_psp_app ? 1 : 0;
    }

    switch (category) {
        case CAT_PSP:
            return g_config.capture_psp ? 1 : 0;
        case CAT_PS1:
            return g_config.capture_ps1 ? 1 : 0;
        case CAT_HOMEBREW:
            return g_config.capture_homebrew ? 1 : 0;
        case CAT_UNKNOWN:
        default:
            return g_config.capture_unknown ? 1 : 0;
    }
}

int plugin_config_should_capture(const DetectedGameInfo *info) {
    if (!info) return 1;

    int is_app = 0;
    if (strcmp(info->category, "PA") == 0) {
        is_app = 1;
    } else if (info->found_pbp_path[0] != '\0') {
        if (strstr(info->found_pbp_path, "/PSP/APP/") != NULL ||
            strstr(info->found_pbp_path, "/psp/app/") != NULL ||
            strstr(info->found_pbp_path, "\\PSP\\APP\\") != NULL ||
            strstr(info->found_pbp_path, "\\psp\\app\\") != NULL) {
            is_app = 1;
        }
    }

    u8 cat = CAT_PSP;
    if (strcmp(info->category, "ME") == 0) {
        cat = CAT_PS1;
    } else if (info->is_homebrew || strncmp(info->game_id, "HBX", 3) == 0 ||
               strcmp(info->category, "MG") == 0 || strcmp(info->category, "MS") == 0) {
        cat = CAT_HOMEBREW;
    } else if (!info->is_identified || info->game_id[0] == '\0') {
        cat = CAT_UNKNOWN;
    }

    return plugin_config_should_capture_category(cat, is_app);
}
