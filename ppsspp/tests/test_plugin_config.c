/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Automated Tests for plugin.dat & Parity
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "mock_pspkernel.h"
#include "plugin_config.h"
#include "game_detector.h"
#include "icon_capture.h"
#include "recovery_manager.h"
#include "journal_consolidator.h"
#include "journal_engine.h"
#include "common/models.h"
#include "common/db_schema.h"
#include <string.h>

static void create_plugin_dat_v4(PluginConfigFile *out, u8 hotkey, u8 icon, u8 psp, u8 ps1, u8 hb, u8 app, u8 unk) {
    memset(out, 0, sizeof(PluginConfigFile));
    out->version = PLUGIN_CONFIG_VERSION;
    out->hotkey_enabled = hotkey;
    out->icon_enabled = icon;
    out->capture_psp = psp;
    out->capture_ps1 = ps1;
    out->capture_homebrew = hb;
    out->capture_psp_app = app;
    out->capture_unknown = unk;
}

static size_t build_test_sfo(u8 *out_buf, const char *disc_id, const char *title, const char *category) {
    memset(out_buf, 0, 512);
    out_buf[0] = 0x00; out_buf[1] = 'P'; out_buf[2] = 'S'; out_buf[3] = 'F';
    put_le32(&out_buf[4], 0x00000101);
    u32 count = 3;
    u32 header_size = 20;
    u32 entries_size = count * 16;
    u32 key_ofs = header_size + entries_size;
    put_le32(&out_buf[8], key_ofs);
    put_le32(&out_buf[16], count);

    const char *k0 = "DISC_ID";
    const char *k1 = "TITLE";
    const char *k2 = "CATEGORY";
    u32 k0_len = (u32)strlen(k0) + 1;
    u32 k1_len = (u32)strlen(k1) + 1;
    u32 k2_len = (u32)strlen(k2) + 1;

    u32 keys_total = k0_len + k1_len + k2_len;
    u32 data_ofs = key_ofs + keys_total;
    while (data_ofs % 4 != 0) data_ofs++;
    put_le32(&out_buf[12], data_ofs);

    memcpy(&out_buf[key_ofs], k0, k0_len);
    memcpy(&out_buf[key_ofs + k0_len], k1, k1_len);
    memcpy(&out_buf[key_ofs + k0_len + k1_len], k2, k2_len);

    u32 d0_len = (u32)strlen(disc_id) + 1;
    u32 d1_len = (u32)strlen(title) + 1;
    u32 d2_len = (u32)strlen(category) + 1;
    u32 d0_ofs = 0;
    u32 d1_ofs = d0_len;
    while (d1_ofs % 4 != 0) d1_ofs++;
    u32 d2_ofs = d1_ofs + d1_len;
    while (d2_ofs % 4 != 0) d2_ofs++;

    memcpy(&out_buf[data_ofs + d0_ofs], disc_id, d0_len);
    memcpy(&out_buf[data_ofs + d1_ofs], title, d1_len);
    memcpy(&out_buf[data_ofs + d2_ofs], category, d2_len);

    u32 e0 = header_size;
    put_le16(&out_buf[e0], 0);
    put_le16(&out_buf[e0 + 2], 0x0204);
    put_le32(&out_buf[e0 + 4], d0_len);
    put_le32(&out_buf[e0 + 8], 16);
    put_le32(&out_buf[e0 + 12], d0_ofs);

    u32 e1 = header_size + 16;
    put_le16(&out_buf[e1], (u16)k0_len);
    put_le16(&out_buf[e1 + 2], 0x0204);
    put_le32(&out_buf[e1 + 4], d1_len);
    put_le32(&out_buf[e1 + 8], 64);
    put_le32(&out_buf[e1 + 12], d1_ofs);

    u32 e2 = header_size + 32;
    put_le16(&out_buf[e2], (u16)(k0_len + k1_len));
    put_le16(&out_buf[e2 + 2], 0x0204);
    put_le32(&out_buf[e2 + 4], d2_len);
    put_le32(&out_buf[e2 + 8], 8);
    put_le32(&out_buf[e2 + 12], d2_ofs);

    return data_ofs + d2_ofs + d2_len;
}

static size_t build_test_pbp(u8 *out_buf, const char *disc_id, const char *title, const char *category) {
    u8 sfo[512];
    size_t sfo_sz = build_test_sfo(sfo, disc_id, title, category);

    memset(out_buf, 0, 2048);
    out_buf[0] = 0x00; out_buf[1] = 'P'; out_buf[2] = 'B'; out_buf[3] = 'P';
    put_le32(&out_buf[4], 0x00010000);

    u32 sfo_ofs = 40;
    u32 icon0_ofs = sfo_ofs + (u32)sfo_sz;
    while (icon0_ofs % 4 != 0) icon0_ofs++;
    u32 end_ofs = icon0_ofs + 16;

    put_le32(&out_buf[8], sfo_ofs);
    put_le32(&out_buf[12], icon0_ofs);
    put_le32(&out_buf[16], icon0_ofs);
    put_le32(&out_buf[20], icon0_ofs);
    put_le32(&out_buf[24], icon0_ofs);
    put_le32(&out_buf[28], icon0_ofs);
    put_le32(&out_buf[32], icon0_ofs);
    put_le32(&out_buf[36], end_ofs);

    memcpy(&out_buf[sfo_ofs], sfo, sfo_sz);
    return end_ofs;
}

/* 1. Valid original file with all flags enabled */
TEST_CASE(test_plugin_config_all_enabled) {
    mock_vfs_reset();
    PluginConfigFile file;
    create_plugin_dat_v4(&file, 1, 1, 1, 1, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));

    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    ASSERT_EQ(cfg->hotkey_enabled, 1);
    ASSERT_EQ(cfg->icon_enabled, 1);
    ASSERT_EQ(cfg->capture_psp, 1);
    ASSERT_EQ(cfg->capture_ps1, 1);
    ASSERT_EQ(cfg->capture_homebrew, 1);
    ASSERT_EQ(cfg->capture_psp_app, 1);
    ASSERT_EQ(cfg->capture_unknown, 1);
}

/* 2. Valid original file with all flags disabled */
TEST_CASE(test_plugin_config_all_disabled) {
    mock_vfs_reset();
    PluginConfigFile file;
    create_plugin_dat_v4(&file, 0, 0, 0, 0, 0, 0, 0);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));

    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    ASSERT_EQ(cfg->hotkey_enabled, 0);
    ASSERT_EQ(cfg->icon_enabled, 0);
    ASSERT_EQ(cfg->capture_psp, 0);
    ASSERT_EQ(cfg->capture_ps1, 0);
    ASSERT_EQ(cfg->capture_homebrew, 0);
    ASSERT_EQ(cfg->capture_psp_app, 0);
    ASSERT_EQ(cfg->capture_unknown, 0);
}

/* 3. Each category individually disabled */
TEST_CASE(test_plugin_config_categories_individual_filtering) {
    mock_vfs_reset();

    DetectedGameInfo psp_game;
    memset(&psp_game, 0, sizeof(psp_game));
    strncpy(psp_game.game_id, "ULUS10160", sizeof(psp_game.game_id) - 1);
    strncpy(psp_game.category, "UG", sizeof(psp_game.category) - 1);
    psp_game.is_identified = 1;
    psp_game.is_homebrew = 0;

    DetectedGameInfo ps1_game;
    memset(&ps1_game, 0, sizeof(ps1_game));
    strncpy(ps1_game.game_id, "SLUS00067", sizeof(ps1_game.game_id) - 1);
    strncpy(ps1_game.category, "ME", sizeof(ps1_game.category) - 1);
    ps1_game.is_identified = 1;

    DetectedGameInfo hb_game;
    memset(&hb_game, 0, sizeof(hb_game));
    strncpy(hb_game.game_id, "HBX608CBD9F", sizeof(hb_game.game_id) - 1);
    strncpy(hb_game.category, "MG", sizeof(hb_game.category) - 1);
    strncpy(hb_game.found_pbp_path, "ms0:/PSP/GAME/SDLPoP/EBOOT.PBP", sizeof(hb_game.found_pbp_path) - 1);
    hb_game.is_identified = 1;
    hb_game.is_homebrew = 1;

    DetectedGameInfo app_game;
    memset(&app_game, 0, sizeof(app_game));
    strncpy(app_game.game_id, "NPIA00013", sizeof(app_game.game_id) - 1);
    strncpy(app_game.category, "MG", sizeof(app_game.category) - 1);
    strncpy(app_game.found_pbp_path, "ms0:/PSP/APP/NPIA00013/EBOOT.PBP", sizeof(app_game.found_pbp_path) - 1);
    app_game.is_identified = 1;
    app_game.is_homebrew = 1;

    DetectedGameInfo unk_game;
    memset(&unk_game, 0, sizeof(unk_game));
    unk_game.is_identified = 0;

    PluginConfigFile file;

    /* A. Only capture_psp disabled */
    create_plugin_dat_v4(&file, 0, 1, 0, 1, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));
    plugin_config_init();
    ASSERT_EQ(plugin_config_should_capture(&psp_game), 0);
    ASSERT_EQ(plugin_config_should_capture(&ps1_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&hb_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&app_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&unk_game), 1);

    /* B. Only capture_ps1 disabled */
    create_plugin_dat_v4(&file, 0, 1, 1, 0, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));
    plugin_config_init();
    ASSERT_EQ(plugin_config_should_capture(&psp_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&ps1_game), 0);
    ASSERT_EQ(plugin_config_should_capture(&hb_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&app_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&unk_game), 1);

    /* C. Only capture_homebrew disabled */
    create_plugin_dat_v4(&file, 0, 1, 1, 1, 0, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));
    plugin_config_init();
    ASSERT_EQ(plugin_config_should_capture(&psp_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&ps1_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&hb_game), 0);
    ASSERT_EQ(plugin_config_should_capture(&app_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&unk_game), 1);

    /* D. Only capture_psp_app disabled */
    create_plugin_dat_v4(&file, 0, 1, 1, 1, 1, 0, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));
    plugin_config_init();
    ASSERT_EQ(plugin_config_should_capture(&psp_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&ps1_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&hb_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&app_game), 0);
    ASSERT_EQ(plugin_config_should_capture(&unk_game), 1);

    /* E. Only capture_unknown disabled */
    create_plugin_dat_v4(&file, 0, 1, 1, 1, 1, 1, 0);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));
    plugin_config_init();
    ASSERT_EQ(plugin_config_should_capture(&psp_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&ps1_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&hb_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&app_game), 1);
    ASSERT_EQ(plugin_config_should_capture(&unk_game), 0);
}

/* 4 & 5. icon_enabled check in icon_capture */
TEST_CASE(test_plugin_config_icon_enabled_respected) {
    mock_vfs_reset();
    PluginConfigFile file;

    /* Write fake valid icon in disc0 */
    u8 png_sig[16] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3, 4, 5, 6, 7, 8 };
    mock_vfs_write_file("disc0:/PSP_GAME/ICON0.PNG", png_sig, sizeof(png_sig));

    /* Case A: icon_enabled = 0 */
    create_plugin_dat_v4(&file, 0, 0, 1, 1, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));
    plugin_config_init();

    int res = ppsspp_capture_icon("ULUS10160", CAT_PSP, "ms0:/PSP/COMMON/GameDiary/icons", "disc0:/PSP_GAME/SYSDIR/BOOT.BIN");
    ASSERT_EQ(res, 0);
    /* Confirm destination file was NOT created! */
    SceIoStat stat;
    ASSERT_TRUE(sceIoGetstat("ms0:/PSP/COMMON/GameDiary/icons/ULUS10160.png", &stat) < 0);

    /* Case B: icon_enabled = 1 */
    create_plugin_dat_v4(&file, 0, 1, 1, 1, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));
    plugin_config_init();

    res = ppsspp_capture_icon("ULUS10160", CAT_PSP, "ms0:/PSP/COMMON/GameDiary/icons", "disc0:/PSP_GAME/SYSDIR/BOOT.BIN");
    ASSERT_EQ(res, 0);
    /* Confirm destination file WAS created! */
    ASSERT_EQ(sceIoGetstat("ms0:/PSP/COMMON/GameDiary/icons/ULUS10160.png", &stat), 0);
}

/* 6. Non-existent file applies safe defaults */
TEST_CASE(test_plugin_config_missing_file_defaults) {
    mock_vfs_reset();
    /* plugin.dat is NOT written */

    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    ASSERT_EQ(cfg->hotkey_enabled, 1);
    ASSERT_EQ(cfg->icon_enabled, 1);
    ASSERT_EQ(cfg->capture_psp, 1);
    ASSERT_EQ(cfg->capture_ps1, 1);
    ASSERT_EQ(cfg->capture_homebrew, 1);
    ASSERT_EQ(cfg->capture_psp_app, 1);
    ASSERT_EQ(cfg->capture_unknown, 1);
}

/* 7. Truncated file (< 32 bytes) */
TEST_CASE(test_plugin_config_truncated_file) {
    mock_vfs_reset();
    u8 truncated[16];
    memset(truncated, 0, sizeof(truncated));
    *(u32*)truncated = PLUGIN_CONFIG_VERSION;
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, truncated, sizeof(truncated));

    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    /* Safe fallback applied */
    ASSERT_EQ(cfg->hotkey_enabled, 1);
    ASSERT_EQ(cfg->icon_enabled, 1);
    ASSERT_EQ(cfg->capture_psp, 1);
}

/* 8. Empty file (0 bytes) */
TEST_CASE(test_plugin_config_empty_file) {
    mock_vfs_reset();
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, "", 0);

    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    ASSERT_EQ(cfg->hotkey_enabled, 1);
    ASSERT_EQ(cfg->icon_enabled, 1);
    ASSERT_EQ(cfg->capture_psp, 1);
}

/* 9. Unexpected file size (> 32 bytes) */
TEST_CASE(test_plugin_config_unexpected_size) {
    mock_vfs_reset();
    u8 oversized[48];
    memset(oversized, 0, sizeof(oversized));
    *(u32*)oversized = PLUGIN_CONFIG_VERSION;
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, oversized, sizeof(oversized));

    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    /* Must reject and keep safe defaults */
    ASSERT_EQ(cfg->hotkey_enabled, 1);
    ASSERT_EQ(cfg->icon_enabled, 1);
    ASSERT_EQ(cfg->capture_psp, 1);
}

/* 10. Invalid values (flag bytes > 1 clamped to fallback) */
TEST_CASE(test_plugin_config_invalid_clamped_values) {
    mock_vfs_reset();
    PluginConfigFile file;
    create_plugin_dat_v4(&file, 99, 255, 12, 88, 77, 44, 33);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));

    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    /* hotkey fallback is 0; icons and captures fallback is 1 */
    ASSERT_EQ(cfg->hotkey_enabled, 0);
    ASSERT_EQ(cfg->icon_enabled, 1);
    ASSERT_EQ(cfg->capture_psp, 1);
    ASSERT_EQ(cfg->capture_ps1, 1);
    ASSERT_EQ(cfg->capture_homebrew, 1);
    ASSERT_EQ(cfg->capture_psp_app, 1);
    ASSERT_EQ(cfg->capture_unknown, 1);
}

/* 11. Reserved fields with non-zero bytes are preserved and do not break parser */
TEST_CASE(test_plugin_config_reserved_bytes_tolerance) {
    mock_vfs_reset();
    PluginConfigFile file;
    create_plugin_dat_v4(&file, 1, 0, 1, 0, 1, 0, 1);
    memset(file.reserved, 0xAA, sizeof(file.reserved));
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file, sizeof(file));

    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    ASSERT_EQ(cfg->hotkey_enabled, 1);
    ASSERT_EQ(cfg->icon_enabled, 0);
    ASSERT_EQ(cfg->capture_psp, 1);
    ASSERT_EQ(cfg->capture_ps1, 0);
    ASSERT_EQ(cfg->capture_homebrew, 1);
    ASSERT_EQ(cfg->capture_psp_app, 0);
    ASSERT_EQ(cfg->capture_unknown, 1);
}

/* 12. Dynamic reload between game launches */
TEST_CASE(test_plugin_config_reload_between_runs) {
    mock_vfs_reset();
    PluginConfigFile file1;
    create_plugin_dat_v4(&file1, 0, 1, 1, 1, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file1, sizeof(file1));

    plugin_config_init();
    ASSERT_EQ(plugin_config_get()->icon_enabled, 1);

    /* User toggles icons off in Homebrew */
    PluginConfigFile file2;
    create_plugin_dat_v4(&file2, 0, 0, 1, 1, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &file2, sizeof(file2));

    /* Next game launch re-initializes */
    plugin_config_init();
    ASSERT_EQ(plugin_config_get()->icon_enabled, 0);
}

/* 13. Retrocompatibility with older schema versions (v1, v2, v3, unsupported) */
TEST_CASE(test_plugin_config_retrocompatibility_v1_v2_v3) {
    mock_vfs_reset();

    /* A. Version 1 */
    PluginConfigFile v1;
    memset(&v1, 0, sizeof(v1));
    v1.version = 1;
    v1.hotkey_enabled = 1;
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &v1, sizeof(v1));
    plugin_config_init();
    ASSERT_EQ(plugin_config_get()->hotkey_enabled, 1);
    ASSERT_EQ(plugin_config_get()->icon_enabled, 1); /* v1 defaults icons to 1 */
    ASSERT_EQ(plugin_config_get()->capture_psp, 1);  /* v1 defaults categories to 1 */

    /* B. Version 2 */
    PluginConfigFile v2;
    memset(&v2, 0, sizeof(v2));
    v2.version = 2;
    v2.hotkey_enabled = 0;
    v2.icon_enabled = 0;
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &v2, sizeof(v2));
    plugin_config_init();
    ASSERT_EQ(plugin_config_get()->hotkey_enabled, 0);
    ASSERT_EQ(plugin_config_get()->icon_enabled, 0); /* v2 reads icons */
    ASSERT_EQ(plugin_config_get()->capture_psp, 1);  /* v2 defaults categories to 1 */

    /* C. Version 3 */
    PluginConfigFile v3;
    memset(&v3, 0, sizeof(v3));
    v3.version = 3;
    v3.hotkey_enabled = 1;
    v3.icon_enabled = 1;
    v3.capture_psp = 0;
    v3.capture_ps1 = 1;
    v3.capture_homebrew = 0;
    v3.capture_psp_app = 1;
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &v3, sizeof(v3));
    plugin_config_init();
    ASSERT_EQ(plugin_config_get()->capture_psp, 0);
    ASSERT_EQ(plugin_config_get()->capture_homebrew, 0);
    ASSERT_EQ(plugin_config_get()->capture_unknown, 1); /* v3 defaults unknown to 1 */

    /* D. Unsupported future version (e.g. 99) */
    PluginConfigFile v99;
    memset(&v99, 0, sizeof(v99));
    v99.version = 99;
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &v99, sizeof(v99));
    plugin_config_init();
    ASSERT_EQ(plugin_config_get()->capture_psp, 1); /* Safe defaults retained */
}

/* 14. Official SFO category "PA" is classified strictly as PSP Application */
TEST_CASE(test_plugin_config_sfo_category_pa_detected_as_psp_app) {
    mock_vfs_reset();

    /* Game with SFO CATEGORY="PA", without explicit /PSP/APP/ in path */
    DetectedGameInfo app_info;
    memset(&app_info, 0, sizeof(app_info));
    strncpy(app_info.game_id, "NPIA00013", sizeof(app_info.game_id) - 1);
    strncpy(app_info.game_title, "SensMe channels", sizeof(app_info.game_title) - 1);
    strncpy(app_info.category, "PA", sizeof(app_info.category) - 1);
    strncpy(app_info.found_pbp_path, "umd0:/EBOOT.PBP", sizeof(app_info.found_pbp_path) - 1);
    app_info.is_identified = 1;

    /* A. capture_psp_app enabled, capture_psp disabled */
    PluginConfigFile cfg;
    create_plugin_dat_v4(&cfg, 0, 1, 0, 1, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &cfg, sizeof(cfg));
    plugin_config_init();
    ASSERT_EQ(plugin_config_should_capture(&app_info), 1);

    /* B. capture_psp_app disabled, capture_psp enabled */
    create_plugin_dat_v4(&cfg, 0, 1, 1, 1, 1, 0, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &cfg, sizeof(cfg));
    plugin_config_init();
    ASSERT_EQ(plugin_config_should_capture(&app_info), 0);
}

/* 15. Directory enumeration probes ms0:/PSP/APP/ for EBOOT.PBP */
TEST_CASE(test_plugin_config_psp_app_directory_discovery) {
    mock_vfs_reset();

    sceIoMkdir("ms0:/PSP", 0777);
    sceIoMkdir("ms0:/PSP/APP", 0777);
    sceIoMkdir("ms0:/PSP/APP/NPIA00013", 0777);

    /* Create realistic PBP with SFO in ms0:/PSP/APP/ */
    u8 pbp_buf[2048];
    size_t pbp_sz = build_test_pbp(pbp_buf, "NPIA00013", "SensMe channels", "PA");
    mock_vfs_write_file("ms0:/PSP/APP/NPIA00013/EBOOT.PBP", pbp_buf, pbp_sz);

    DetectedGameInfo info;
    memset(&info, 0, sizeof(info));
    int res = game_detector_probe_active_pbp(&info);
    ASSERT_EQ(res, GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_TRUE(strstr(info.found_pbp_path, "ms0:/PSP/APP/NPIA00013/EBOOT.PBP") != NULL);
}

/* 16. Pending historical journals are consolidated even when current game is disabled in plugin.dat */
TEST_CASE(test_plugin_config_boot_consolidation_when_current_game_disabled) {
    mock_vfs_reset();

    /* Create historical pending journal from previous game ULUS10160 */
    sceIoMkdir("ms0:/PSP", 0777);
    sceIoMkdir("ms0:/PSP/COMMON", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary/db", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary/db/journals", 0777);

    JournalEngine engine;
    ASSERT_EQ(journal_engine_open(&engine, "ms0:/PSP/COMMON/GameDiary/db/journals/jrn_ULUS10160.dat"), GDIARY_OK);
    JournalRecordV2 rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq_num = 1;
    rec.session_id = 1;
    rec.session_start_ts = 1700000000;
    rec.slice_duration_s = 60;
    rec.session_duration_s = 60;
    rec.flags = JRNL_FLAG_NOMINAL;
    rec.wall_year = 2026;
    rec.wall_month = 11;
    rec.wall_day = 20;
    rec.wall_status = 0x01;
    ASSERT_EQ(journal_engine_append(&engine, &rec), GDIARY_OK);
    journal_engine_close(&engine);

    /* Configure plugin.dat with capture_psp = 0 (current game disabled) */
    PluginConfigFile cfg;
    create_plugin_dat_v4(&cfg, 0, 1, 0, 1, 1, 1, 1);
    mock_vfs_write_file(PLUGIN_CONFIG_DEFAULT_PATH, &cfg, sizeof(cfg));

    plugin_config_init();
    ASSERT_EQ(plugin_config_get()->capture_psp, 0);

    /* Boot recovery and consolidation runs unconditionally */
    RecoveryResult boot_rec;
    recovery_manager_check_and_recover("ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals", &boot_rec);
    ConsolidatorContext cctx;
    ASSERT_EQ(journal_consolidator_init(&cctx, "ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals"), GDIARY_OK);
    int cons_res = journal_consolidator_run(&cctx);
    ASSERT_TRUE(cons_res >= 0);

    /* Verify historical games.dat and sessions.dat were consolidated! */
    SceIoStat stat;
    ASSERT_EQ(sceIoGetstat("ms0:/PSP/COMMON/GameDiary/db/games.dat", &stat), 0);
    ASSERT_EQ(sceIoGetstat("ms0:/PSP/COMMON/GameDiary/db/sessions.dat", &stat), 0);
    ASSERT_EQ(stat.st_size, sizeof(SessionEntry)); /* Exactly 1 session entry = 12 bytes! */
}

TEST_CASE(test_plugin_config_set_tracker_and_write_errors) {
    mock_vfs_reset();

    /* Initialize default config and toggle tracker via plugin_config_set_tracker_enabled */
    plugin_config_init();
    ASSERT_EQ(plugin_config_set_tracker_enabled(0), 0);
    ASSERT_EQ(plugin_config_is_tracker_enabled(), 0);
    ASSERT_EQ(plugin_config_set_tracker_enabled(1), 0);
    ASSERT_EQ(plugin_config_is_tracker_enabled(), 1);

    /* NULL path falls back to PLUGIN_CONFIG_DEFAULT_PATH */
    ASSERT_EQ(plugin_config_set_tracker_enabled_with_path(NULL, 0), 0);
    ASSERT_EQ(plugin_config_set_tracker_enabled_with_path(NULL, 1), 0);

    /* Open failure on .tmp write (1st open reads existing file, 2nd open creates .tmp -> L233) */
    PluginConfigFile err_cfg;
    create_plugin_dat_v4(&err_cfg, 1, 1, 1, 1, 1, 1, 1);
    mock_vfs_write_file("ms0:/cfg_err.dat", &err_cfg, sizeof(err_cfg));
    mock_set_fail_open_skip(1, 1);
    ASSERT_EQ(plugin_config_set_tracker_enabled_with_path("ms0:/cfg_err.dat", 0), -1);
    mock_set_fail_open_skip(0, 0);

    /* Rename failure falls back to direct target_path write and still succeeds */
    mock_set_fail_rename(1);
    ASSERT_EQ(plugin_config_set_tracker_enabled_with_path("ms0:/cfg_fallback.dat", 0), 0);
    mock_set_fail_rename(0);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/cfg_fallback.dat"));

    /* Write failure cleans up .tmp and returns -2 */
    mock_set_fail_write(1);
    ASSERT_EQ(plugin_config_set_tracker_enabled_with_path("ms0:/cfg_werr.dat", 0), -2);
    mock_set_fail_write(0);

    /* v1 plugin.dat upgrade path inside plugin_config_set_tracker_enabled_with_path */
    PluginConfigFile v1cfg;
    memset(&v1cfg, 0, sizeof(v1cfg));
    v1cfg.version = PLUGIN_CONFIG_VERSION_V1;
    v1cfg.hotkey_enabled = 1;
    mock_vfs_write_file("ms0:/cfg_v1.dat", &v1cfg, sizeof(v1cfg));
    ASSERT_EQ(plugin_config_set_tracker_enabled_with_path("ms0:/cfg_v1.dat", 0), 0);

    /* clear_legacy_tracker_disabled_with_path error paths */
    ASSERT_EQ(plugin_config_clear_legacy_tracker_disabled_with_path("ms0:/missing_cfg.dat"), -1);
    mock_set_fail_write(1);
    ASSERT_EQ(plugin_config_clear_legacy_tracker_disabled_with_path("ms0:/cfg_v1.dat"), -2);
    mock_set_fail_write(0);
    mock_set_fail_rename(1);
    ASSERT_EQ(plugin_config_clear_legacy_tracker_disabled_with_path("ms0:/cfg_v1.dat"), 0);
    mock_set_fail_rename(0);
}

void run_plugin_config_tests(void) {
    RUN_TEST(test_plugin_config_all_enabled);
    RUN_TEST(test_plugin_config_all_disabled);
    RUN_TEST(test_plugin_config_categories_individual_filtering);
    RUN_TEST(test_plugin_config_icon_enabled_respected);
    RUN_TEST(test_plugin_config_missing_file_defaults);
    RUN_TEST(test_plugin_config_truncated_file);
    RUN_TEST(test_plugin_config_empty_file);
    RUN_TEST(test_plugin_config_unexpected_size);
    RUN_TEST(test_plugin_config_invalid_clamped_values);
    RUN_TEST(test_plugin_config_reserved_bytes_tolerance);
    RUN_TEST(test_plugin_config_reload_between_runs);
    RUN_TEST(test_plugin_config_retrocompatibility_v1_v2_v3);
    RUN_TEST(test_plugin_config_sfo_category_pa_detected_as_psp_app);
    RUN_TEST(test_plugin_config_psp_app_directory_discovery);
    RUN_TEST(test_plugin_config_boot_consolidation_when_current_game_disabled);
    RUN_TEST(test_plugin_config_set_tracker_and_write_errors);
}
