/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Plugin Configuration Interface
 *
 *  Compatible with GameDiary PSP plugin.dat Schema v1-v4
 * -------------------------------------------------------------
 */

#ifndef _PPSSPP_PLUGIN_CONFIG_H_
#define _PPSSPP_PLUGIN_CONFIG_H_

#include <psptypes.h>
#include <stddef.h>
#include "game_detector.h"

#define PLUGIN_CONFIG_FILE_SIZE  32
#define PLUGIN_CONFIG_VERSION    4
#define PLUGIN_CONFIG_VERSION_V1 1
#define PLUGIN_CONFIG_VERSION_V2 2
#define PLUGIN_CONFIG_VERSION_V3 3

#define PLUGIN_CONFIG_DEFAULT_PATH "ms0:/PSP/COMMON/GameDiary/plugin.dat"

#pragma pack(push, 1)
typedef struct {
    u32 version;          /* Offset 0, 4B: Schema version (1, 2, 3 or 4) */
    u8  hotkey_enabled;   /* Offset 4, 1B: L+R+SELECT in-game hotkey (0=off, 1=on) */
    u8  icon_enabled;     /* Offset 5, 1B: Save game icons (0=off, 1=on) */
    u8  capture_psp;      /* Offset 6, 1B: Track PSP UMD/ISO games (0=off, 1=on) */
    u8  capture_ps1;      /* Offset 7, 1B: Track PS1 POPS games (0=off, 1=on) */
    u8  capture_homebrew; /* Offset 8, 1B: Track Homebrews (0=off, 1=on) */
    u8  capture_psp_app;  /* Offset 9, 1B: Track official PSP Apps (0=off, 1=on) */
    u8  capture_unknown;  /* Offset 10, 1B: Track unknown titles (0=off, 1=on) */
    u8  reserved[21];     /* Offset 11, 21B: Reserved padding (canonical PSP schema) */
} PluginConfigFile;
#pragma pack(pop)

_Static_assert(sizeof(PluginConfigFile) == PLUGIN_CONFIG_FILE_SIZE, "plugin.dat must stay 32 bytes");
_Static_assert(offsetof(PluginConfigFile, version) == 0, "version offset mismatch");
_Static_assert(offsetof(PluginConfigFile, hotkey_enabled) == 4, "hotkey_enabled offset mismatch");
_Static_assert(offsetof(PluginConfigFile, icon_enabled) == 5, "icon_enabled offset mismatch");
_Static_assert(offsetof(PluginConfigFile, capture_psp) == 6, "capture_psp offset mismatch");
_Static_assert(offsetof(PluginConfigFile, capture_ps1) == 7, "capture_ps1 offset mismatch");
_Static_assert(offsetof(PluginConfigFile, capture_homebrew) == 8, "capture_homebrew offset mismatch");
_Static_assert(offsetof(PluginConfigFile, capture_psp_app) == 9, "capture_psp_app offset mismatch");
_Static_assert(offsetof(PluginConfigFile, capture_unknown) == 10, "capture_unknown offset mismatch");
_Static_assert(offsetof(PluginConfigFile, reserved) == 11, "reserved offset mismatch");

typedef struct {
    u8 hotkey_enabled;
    u8 icon_enabled;
    u8 capture_psp;
    u8 capture_ps1;
    u8 capture_homebrew;
    u8 capture_psp_app;
    u8 capture_unknown;
    u8 tracker_enabled;   /* 1 = ON/active (default), 0 = OFF/disabled */
} PluginConfigRuntime;

/* Initialize and read plugin.dat from default path */
void plugin_config_init(void);

/* Initialize and read plugin.dat from custom path (useful for testing) */
void plugin_config_init_with_path(const char *path);

/* Get current cached runtime configuration */
const PluginConfigRuntime *plugin_config_get(void);

/* Query whether tracker is currently enabled */
int plugin_config_is_tracker_enabled(void);

/* Persist updated tracker state into plugin.dat */
int plugin_config_set_tracker_enabled(int enabled);
int plugin_config_set_tracker_enabled_with_path(const char *path, int enabled);

/* Check if loaded plugin.dat contains transitional tracker_disabled byte (offset 11 == 1) */
int plugin_config_has_legacy_tracker_disabled(void);

/* Atomically clear legacy tracker_disabled byte in plugin.dat, restoring canonical 32B schema */
int plugin_config_clear_legacy_tracker_disabled(void);
int plugin_config_clear_legacy_tracker_disabled_with_path(const char *path);

/* Check if the given game info should be captured according to preferences */
int plugin_config_should_capture(const DetectedGameInfo *info);

/* Check category directly */
int plugin_config_should_capture_category(u8 category, int is_psp_app);

#endif /* _PPSSPP_PLUGIN_CONFIG_H_ */
