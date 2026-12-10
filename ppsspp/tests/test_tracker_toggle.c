/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Unit Tests for Tracker Toggle & Persistence
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "mock_pspkernel.h"
#include "plugin_config.h"
#include "tracker_core.h"
#include "tracker_db.h"
#include "osd_notification.h"
#include "common/storage.h"
#include "common/db_schema.h"
#include "common/utils.h"
#include <string.h>

int main_test_get_runtime_state(void);
void main_test_set_runtime_state(int st);
int main_test_get_dirty_compensation(void);
void main_test_set_dirty_compensation(int c);
TrackerCore *main_test_get_tracker(void);
void main_test_set_boot_osd_pending(int p);
int  main_test_get_boot_osd_pending(void);
void main_test_set_load_state_osd_pending(int p);
int  main_test_get_load_state_osd_pending(void);
void main_test_set_error_cause(int c);
int  main_test_get_error_cause(void);
void main_test_evaluate_boot_state(const DetectedGameInfo *info);
void main_test_handle_hotkey_toggle(const DetectedGameInfo *info);
int  main_test_reconcile_with_disk(const DetectedGameInfo *info);
void main_test_process_hook_and_auto_osd(const DetectedGameInfo *info, int hook_res, u32 now_ms, u32 *last_tick_ms);
int  main_test_poll_and_switch_game(DetectedGameInfo *info, GameProbeFingerprint *fp, DetectedGameInfo *cand,
                                    int *hits, int hook_res, u32 now_ms, u32 *last_tick_ms);

#define TEST_CONFIG_PATH "ms0:/PSP/COMMON/GameDiary/plugin.dat"
#define TEST_DB_DIR      "ms0:/PSP/COMMON/GameDiary/db"
#define TEST_JRN_DIR     "ms0:/PSP/COMMON/GameDiary/db/journals"

static void create_test_sfo(u8 *out_buf, const char *disc_id, const char *title, const char *category) {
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
}

static void test_toggle_persistence_and_preservation(void) {
    mock_vfs_reset();

    /* 1. Setup custom v4 plugin.dat on disk */
    PluginConfigFile cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = PLUGIN_CONFIG_VERSION;
    cfg.hotkey_enabled   = 1;
    cfg.icon_enabled     = 0;
    cfg.capture_psp      = 1;
    cfg.capture_ps1      = 0;
    cfg.capture_homebrew = 1;
    cfg.capture_psp_app  = 0;
    cfg.capture_unknown  = 1;
    cfg.reserved[0]      = 0; /* Initially ON */

    SceUID fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, &cfg, sizeof(cfg));
    sceIoClose(fd);

    /* 2. Load configuration */
    plugin_config_init_with_path(TEST_CONFIG_PATH);
    const PluginConfigRuntime *rt = plugin_config_get();
    ASSERT_EQ(rt->hotkey_enabled, 1);
    ASSERT_EQ(rt->icon_enabled, 0);
    ASSERT_EQ(rt->capture_psp, 1);
    ASSERT_EQ(rt->capture_ps1, 0);
    ASSERT_EQ(rt->capture_homebrew, 1);
    ASSERT_EQ(rt->capture_psp_app, 0);
    ASSERT_EQ(rt->capture_unknown, 1);
    ASSERT_EQ(rt->tracker_enabled, 1);
    ASSERT_EQ(plugin_config_is_tracker_enabled(), 1);

    /* 3. Toggle to OFF */
    int res = plugin_config_set_tracker_enabled_with_path(TEST_CONFIG_PATH, 0);
    ASSERT_EQ(res, 0);
    ASSERT_EQ(plugin_config_is_tracker_enabled(), 0);

    /* 4. Verify disk contents after toggle to OFF */
    fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(fd >= 0);
    PluginConfigFile read_cfg;
    memset(&read_cfg, 0, sizeof(read_cfg));
    int bytes = sceIoRead(fd, &read_cfg, sizeof(read_cfg));
    sceIoClose(fd);

    ASSERT_EQ(bytes, 32);
    ASSERT_EQ(read_cfg.version, PLUGIN_CONFIG_VERSION);
    ASSERT_EQ(read_cfg.hotkey_enabled, 1);
    ASSERT_EQ(read_cfg.icon_enabled, 0);
    ASSERT_EQ(read_cfg.capture_psp, 1);
    ASSERT_EQ(read_cfg.capture_ps1, 0);
    ASSERT_EQ(read_cfg.capture_homebrew, 1);
    ASSERT_EQ(read_cfg.capture_psp_app, 0);
    ASSERT_EQ(read_cfg.capture_unknown, 1);
    ASSERT_EQ(read_cfg.reserved[0], 1); /* Successfully marked as OFF */

    /* 5. Toggle back to ON */
    res = plugin_config_set_tracker_enabled_with_path(TEST_CONFIG_PATH, 1);
    ASSERT_EQ(res, 0);
    ASSERT_EQ(plugin_config_is_tracker_enabled(), 1);

    /* 6. Verify disk contents after toggle to ON */
    fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(fd >= 0);
    memset(&read_cfg, 0, sizeof(read_cfg));
    bytes = sceIoRead(fd, &read_cfg, sizeof(read_cfg));
    sceIoClose(fd);

    ASSERT_EQ(bytes, 32);
    ASSERT_EQ(read_cfg.reserved[0], 0); /* Marked as ON */
    ASSERT_EQ(read_cfg.hotkey_enabled, 1);
    ASSERT_EQ(read_cfg.icon_enabled, 0);
}

static void test_toggle_write_failure_safety(void) {
    mock_vfs_reset();

    /* Write valid configuration */
    PluginConfigFile cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = PLUGIN_CONFIG_VERSION;
    cfg.hotkey_enabled = 1;
    cfg.reserved[0] = 0;

    SceUID fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, &cfg, sizeof(cfg));
    sceIoClose(fd);

    plugin_config_init_with_path(TEST_CONFIG_PATH);

    /* Force write failure */
    mock_set_fail_write(1);
    int res = plugin_config_set_tracker_enabled_with_path(TEST_CONFIG_PATH, 0);
    ASSERT_TRUE(res < 0);

    /* Verify original file remained intact */
    fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(fd >= 0);
    PluginConfigFile check;
    memset(&check, 0, sizeof(check));
    int n = sceIoRead(fd, &check, sizeof(check));
    sceIoClose(fd);

    ASSERT_EQ(n, 32);
    ASSERT_EQ(check.version, PLUGIN_CONFIG_VERSION);
    ASSERT_EQ(check.reserved[0], 0);
}

static void test_tracker_no_playtime_credited_while_off(void) {
    mock_vfs_reset();

    /* Setup mock game disc0 */
    u8 sfo[512];
    create_test_sfo(sfo, "ULES-00123", "Test Title", "UG");
    SceUID fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, sfo, sizeof(sfo));
    sceIoClose(fd);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);

    /* Tick for 10 seconds while active */
    for (int i = 0; i < 10; i++) {
        mock_set_simulated_tick(1000000ULL + (u64)i * 1000000ULL);
        tracker_core_tick(&core);
    }
    u32 credited_before_pause = core.slice_accumulated_credited_s + (u32)core.session_accumulated_credited_s;
    ASSERT_TRUE(credited_before_pause > 0);

    /* Pause tracker */
    ASSERT_EQ(tracker_core_pause(&core), GDIARY_OK);
    ASSERT_EQ(core.is_paused, 1);

    /* Tick for another 15 seconds while paused */
    for (int i = 10; i < 25; i++) {
        mock_set_simulated_tick(1000000ULL + (u64)i * 1000000ULL);
        tracker_core_tick(&core);
    }

    /* Verify total credited duration did NOT increase during pause */
    u32 credited_during_pause = core.slice_accumulated_credited_s + (u32)core.session_accumulated_credited_s;
    ASSERT_EQ(credited_during_pause, credited_before_pause);

    tracker_core_shutdown(&core);
}

static void test_tracker_resumption_no_retroactive_credit(void) {
    mock_vfs_reset();

    u8 sfo[512];
    create_test_sfo(sfo, "ULES-00123", "Test Title", "UG");
    SceUID fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, sfo, sizeof(sfo));
    sceIoClose(fd);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);

    /* Stabilize clock (5 samples) and run nominal for 5 seconds */
    for (int i = 0; i < 10; i++) {
        mock_set_simulated_tick(1000000ULL + (u64)i * 1000000ULL);
        tracker_core_tick(&core);
    }

    /* Pause tracker */
    ASSERT_EQ(tracker_core_pause(&core), GDIARY_OK);

    /* Advance time by 10 minutes (600 seconds) while paused */
    u64 jump_tick = 1000000ULL + 10ULL * 1000000ULL + 600ULL * 1000000ULL;
    mock_set_simulated_tick(jump_tick);

    /* Resume tracker */
    ASSERT_EQ(tracker_core_resume(&core), GDIARY_OK);
    ASSERT_EQ(core.is_paused, 0);

    /* Tick exactly 1 nominal second */
    mock_set_simulated_tick(jump_tick + 1000000ULL);
    u32 slice_before = core.slice_accumulated_credited_s;
    tracker_core_tick(&core);
    u32 slice_after = core.slice_accumulated_credited_s;

    /* The increase must be at most 1 second, NOT 601 seconds! */
    ASSERT_TRUE((slice_after - slice_before) <= 1);

    tracker_core_shutdown(&core);
}

static void test_tracker_no_duplicate_sessions(void) {
    mock_vfs_reset();

    u8 sfo[512];
    create_test_sfo(sfo, "ULES-00999", "Session Continuity Game", "UG");
    SceUID fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, sfo, sizeof(sfo));
    sceIoClose(fd);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);

    /* Run 70 seconds to log initial session (>= 60s requirement) */
    for (int i = 0; i < 70; i++) {
        mock_set_simulated_tick(1000000ULL + (u64)i * 1000000ULL);
        tracker_core_tick(&core);
    }
    ASSERT_TRUE(core.current_session_offset >= 0);
    SceOff initial_offset = core.current_session_offset;

    /* Pause tracker */
    ASSERT_EQ(tracker_core_pause(&core), GDIARY_OK);

    /* Resume on the same calendar day */
    ASSERT_EQ(tracker_core_resume(&core), GDIARY_OK);

    /* Run another 70 seconds */
    for (int i = 70; i < 140; i++) {
        mock_set_simulated_tick(1000000ULL + (u64)i * 1000000ULL);
        tracker_core_tick(&core);
    }

    /* Offset should be identical (updated in-place, NOT duplicated) */
    ASSERT_EQ(core.current_session_offset, initial_offset);

    tracker_core_shutdown(&core);

    /* Read sessions.dat and verify exactly 1 session entry exists for UID */
    char s_path[160];
    snprintf(s_path, sizeof(s_path), "%s/sessions.dat", TEST_DB_DIR);
    fd = sceIoOpen(s_path, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(fd >= 0);
    SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
    ASSERT_EQ(sz, (SceOff)sizeof(SessionEntry)); /* Exactly 1 session! No duplicates! */
    sceIoClose(fd);
}

static void test_plugin_dat_legacy_layout_and_roundtrip_preservation(void) {
    mock_vfs_reset();

    /* 1. Simulate exact raw 32-byte layout written by GameDiary Homebrew */
    u8 raw_dat[32];
    memset(raw_dat, 0, sizeof(raw_dat));
    put_le32(&raw_dat[0], 4); /* version = 4 */
    raw_dat[4] = 1;  /* hotkey_enabled = 1 */
    raw_dat[5] = 0;  /* icon_enabled = 0 */
    raw_dat[6] = 1;  /* capture_psp = 1 */
    raw_dat[7] = 0;  /* capture_ps1 = 0 */
    raw_dat[8] = 1;  /* capture_homebrew = 1 */
    raw_dat[9] = 0;  /* capture_psp_app = 0 */
    raw_dat[10] = 1; /* capture_unknown = 1 */
    raw_dat[11] = 0; /* Homebrew reserved[0] is 0x00 */
    for (int i = 12; i < 32; i++) {
        raw_dat[i] = (u8)(0xA0 + i); /* distinctive non-zero reserved bytes */
    }

    SceUID fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, raw_dat, sizeof(raw_dat));
    sceIoClose(fd);

    /* 2. Load configuration: verify all fields and default tracker state */
    plugin_config_init_with_path(TEST_CONFIG_PATH);
    const PluginConfigRuntime *rt = plugin_config_get();
    ASSERT_EQ(rt->hotkey_enabled, 1);
    ASSERT_EQ(rt->icon_enabled, 0);
    ASSERT_EQ(rt->capture_psp, 1);
    ASSERT_EQ(rt->capture_ps1, 0);
    ASSERT_EQ(rt->capture_homebrew, 1);
    ASSERT_EQ(rt->capture_psp_app, 0);
    ASSERT_EQ(rt->capture_unknown, 1);
    ASSERT_EQ(rt->tracker_enabled, 1); /* Byte 11 was 0, so tracker defaults to ON! */
    ASSERT_EQ(plugin_config_is_tracker_enabled(), 1);

    /* 3. Toggle tracker OFF and save */
    int ret = plugin_config_set_tracker_enabled_with_path(TEST_CONFIG_PATH, 0);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(plugin_config_is_tracker_enabled(), 0);

    /* 4. Directly inspect raw 32 bytes on disk */
    u8 verify_raw[32];
    memset(verify_raw, 0, sizeof(verify_raw));
    fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(fd >= 0);
    int read_bytes = sceIoRead(fd, verify_raw, sizeof(verify_raw));
    sceIoClose(fd);

    ASSERT_EQ(read_bytes, 32);
    ASSERT_EQ(get_le32(&verify_raw[0]), 4);
    ASSERT_EQ(verify_raw[4], 1);  /* hotkey preserved */
    ASSERT_EQ(verify_raw[5], 0);  /* icon preserved */
    ASSERT_EQ(verify_raw[6], 1);  /* psp preserved */
    ASSERT_EQ(verify_raw[7], 0);  /* ps1 preserved */
    ASSERT_EQ(verify_raw[8], 1);  /* homebrew preserved */
    ASSERT_EQ(verify_raw[9], 0);  /* psp_app preserved */
    ASSERT_EQ(verify_raw[10], 1); /* capture_unknown preserved */
    ASSERT_EQ(verify_raw[11], 1); /* tracker_disabled toggled to 1 (OFF) */
    for (int i = 12; i < 32; i++) {
        ASSERT_EQ(verify_raw[i], (u8)(0xA0 + i)); /* reserved bytes intact! */
    }

    /* 5. Reload in fresh init and verify runtime */
    plugin_config_init_with_path(TEST_CONFIG_PATH);
    rt = plugin_config_get();
    ASSERT_EQ(rt->hotkey_enabled, 1);
    ASSERT_EQ(rt->icon_enabled, 0);
    ASSERT_EQ(rt->capture_psp, 1);
    ASSERT_EQ(rt->capture_ps1, 0);
    ASSERT_EQ(rt->capture_homebrew, 1);
    ASSERT_EQ(rt->capture_psp_app, 0);
    ASSERT_EQ(rt->capture_unknown, 1);
    ASSERT_EQ(rt->tracker_enabled, 0);
    ASSERT_EQ(plugin_config_is_tracker_enabled(), 0);

    /* 6. Test legacy v3 migration (file without capture_unknown) */
    memset(raw_dat, 0, sizeof(raw_dat));
    put_le32(&raw_dat[0], 3); /* version = 3 */
    raw_dat[4] = 1; /* hotkey */
    raw_dat[5] = 0; /* icon */
    raw_dat[6] = 1; /* psp */
    raw_dat[7] = 1; /* ps1 */
    raw_dat[8] = 0; /* homebrew */
    raw_dat[9] = 1; /* psp_app */
    /* byte 10 was in reserved for v3 */
    fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, raw_dat, sizeof(raw_dat));
    sceIoClose(fd);

    plugin_config_init_with_path(TEST_CONFIG_PATH);
    rt = plugin_config_get();
    ASSERT_EQ(rt->hotkey_enabled, 1);
    ASSERT_EQ(rt->icon_enabled, 0);
    ASSERT_EQ(rt->capture_psp, 1);
    ASSERT_EQ(rt->capture_ps1, 1);
    ASSERT_EQ(rt->capture_homebrew, 0);
    ASSERT_EQ(rt->capture_psp_app, 1);
    ASSERT_EQ(rt->capture_unknown, 1); /* defaults to 1 for v3 */
    ASSERT_EQ(rt->tracker_enabled, 1); /* defaults to 1 */

    /* Toggle to OFF and verify promotion to v4 with fields preserved */
    ret = plugin_config_set_tracker_enabled_with_path(TEST_CONFIG_PATH, 0);
    ASSERT_EQ(ret, 0);
    fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoRead(fd, verify_raw, sizeof(verify_raw));
    sceIoClose(fd);
    ASSERT_EQ(get_le32(&verify_raw[0]), 4);
    ASSERT_EQ(verify_raw[4], 1);
    ASSERT_EQ(verify_raw[5], 0);
    ASSERT_EQ(verify_raw[6], 1);
    ASSERT_EQ(verify_raw[7], 1);
    ASSERT_EQ(verify_raw[8], 0);
    ASSERT_EQ(verify_raw[9], 1);
    ASSERT_EQ(verify_raw[10], 1); /* capture_unknown promoted safely */
    ASSERT_EQ(verify_raw[11], 1); /* tracker_disabled = 1 */
}

static void test_tracker_db_tri_state_queries(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");

    /* 1. File does not exist yet: returns NOT_FOUND */
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_ERR_NOT_FOUND);

    /* 2. Add game: file created and game blocked */
    ASSERT_EQ(tracker_db_add("ULES00123"), 0);
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_BLOCKED);

    /* 3. Query other game: returns ACTIVE (not blocked) */
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_ACTIVE);

    /* 4. Query invalid ID: returns ERR_INVALID_ARG */
    ASSERT_EQ((int)tracker_db_query(NULL), (int)TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ((int)tracker_db_query(""), (int)TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ((int)tracker_db_query("TOOLONG_GAME_ID_1234567"), (int)TRACKER_DB_ERR_INVALID_ARG);

    /* 5. Simulate I/O error on read: returns ERR_IO */
    mock_set_fail_read(1);
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_ERR_IO);
    mock_set_fail_read(0);

    /* 6. Corrupt magic: returns ERR_CORRUPT */
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/tracker.dat", "BADMAGIC12345678", 16);
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_ERR_CORRUPT);

    /* 7. Non-destructive guarantee: tracker_db_add on corrupt DB returns ERR_CORRUPT and does NOT overwrite */
    ASSERT_EQ(tracker_db_add("ULES00123"), (int)TRACKER_DB_ERR_CORRUPT);
    u8 corrupt_chk[16];
    size_t out_sz = 0;
    mock_vfs_read_file("ms0:/PSP/COMMON/GameDiary/tracker.dat", corrupt_chk, sizeof(corrupt_chk), &out_sz);
    ASSERT_EQ(memcmp(corrupt_chk, "BADMAGIC", 8), 0);

    /* 8. Non-destructive guarantee: tracker_db_remove on corrupt DB returns ERR_CORRUPT */
    ASSERT_EQ(tracker_db_remove("ULES00123"), (int)TRACKER_DB_ERR_CORRUPT);
}

static void test_tracker_db_per_game_independence(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");

    /* Add Game A (Prince of Persia) and Game B (GTA) */
    ASSERT_EQ(tracker_db_add("ULES00123"), 0);
    ASSERT_EQ(tracker_db_add("ULUS10160"), 0);

    /* Both are blocked */
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_BLOCKED);

    /* Remove Game A (turn ON tracking for Prince of Persia) */
    ASSERT_EQ(tracker_db_remove("ULES00123"), 0);

    /* Game A is now ACTIVE, but Game B REMAINS BLOCKED! */
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_ACTIVE);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_BLOCKED);

    /* Add Game C (Homebrew) */
    ASSERT_EQ(tracker_db_add("HBX000001"), 0);

    /* Game A remains ACTIVE, Game B remains BLOCKED, Game C is BLOCKED */
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_ACTIVE);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ((int)tracker_db_query("HBX000001"), (int)TRACKER_DB_STATE_BLOCKED);

    /* Remove Game B */
    ASSERT_EQ(tracker_db_remove("ULUS10160"), 0);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_ACTIVE);
    ASSERT_EQ((int)tracker_db_query("HBX000001"), (int)TRACKER_DB_STATE_BLOCKED);
}

static void test_tracker_core_reconcile_force_pause_zero_io(void) {
    mock_vfs_reset();

    /* Setup mock game disc0 */
    u8 sfo[512];
    create_test_sfo(sfo, "ULES-00123", "Test Title", "UG");
    SceUID fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, sfo, sizeof(sfo));
    sceIoClose(fd);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);

    /* Run 15 ticks while active to populate accumulators */
    for (int i = 0; i < 15; i++) {
        mock_set_simulated_tick(1000000ULL + (u64)i * 1000000ULL);
        tracker_core_tick(&core);
    }
    ASSERT_TRUE(core.slice_accumulated_credited_s > 0);
    ASSERT_TRUE(core.ticks_since_last_flush > 0);

    char jpath[280];
    snprintf(jpath, sizeof(jpath), "%s/jrn_ULES00123.dat", TEST_JRN_DIR);
    size_t sz_before = mock_vfs_get_file_size(jpath);

    /* Reconcile force pause must execute strictly in memory with ZERO write I/O */
    tracker_core_reconcile_force_pause(&core);

    ASSERT_EQ(core.is_paused, 1);
    ASSERT_EQ(core.slice_accumulated_credited_s, 0);
    ASSERT_EQ(core.slice_accumulated_discarded_s, 0);
    ASSERT_EQ(core.slice_accumulated_indet_s, 0);
    ASSERT_EQ(core.canonical_pending_seconds, 0);
    ASSERT_EQ(core.ticks_since_last_flush, 0);

    /* Verify 0 bytes written to journal file */
    size_t sz_after = mock_vfs_get_file_size(jpath);
    ASSERT_EQ(sz_before, sz_after);

    /* Subsequent ticks while paused must not credit any time */
    for (int i = 15; i < 25; i++) {
        mock_set_simulated_tick(1000000ULL + (u64)i * 1000000ULL);
        tracker_core_tick(&core);
    }
    ASSERT_EQ(core.slice_accumulated_credited_s, 0);

    tracker_core_shutdown(&core);
}

static void test_per_game_legacy_migration_from_plugin_dat(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");

    /* Create legacy plugin.dat with reserved[0] = 1 (tracker_disabled = 1) */
    PluginConfigFile cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = PLUGIN_CONFIG_VERSION;
    cfg.hotkey_enabled = 1;
    cfg.capture_psp = 1;
    cfg.reserved[0] = 1;

    SceUID fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, &cfg, sizeof(cfg));
    sceIoClose(fd);

    plugin_config_init_with_path(TEST_CONFIG_PATH);
    ASSERT_EQ(plugin_config_has_legacy_tracker_disabled(), 1);

    /* Perform migration: add active game to tracker.dat and clear byte 11 */
    ASSERT_EQ(tracker_db_add("ULES00123"), 0);
    plugin_config_clear_legacy_tracker_disabled();

    /* Verify legacy flag is now 0 */
    ASSERT_EQ(plugin_config_has_legacy_tracker_disabled(), 0);

    /* Verify game is blocked in tracker.dat */
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_BLOCKED);

    /* Reload plugin.dat from disk and verify byte 11 was atomically zeroed */
    fd = sceIoOpen(TEST_CONFIG_PATH, PSP_O_RDONLY, 0777);
    ASSERT_TRUE(fd >= 0);
    PluginConfigFile check_cfg;
    memset(&check_cfg, 0, sizeof(check_cfg));
    sceIoRead(fd, &check_cfg, sizeof(check_cfg));
    sceIoClose(fd);
    ASSERT_EQ(check_cfg.reserved[0], 0);

    /* Migration is idempotent: second check does nothing */
    plugin_config_init_with_path(TEST_CONFIG_PATH);
    ASSERT_EQ(plugin_config_has_legacy_tracker_disabled(), 0);
}

static void test_tracker_transactional_rollback_and_compensation(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");

    /* Initially block game */
    ASSERT_EQ(tracker_db_add("ULES00123"), 0);
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_BLOCKED);

    /* Setup mock game disc0 */
    u8 sfo[512];
    create_test_sfo(sfo, "ULES-00123", "Test Title", "UG");
    SceUID fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, sfo, sizeof(sfo));
    sceIoClose(fd);

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);

    /* 1. Toggle ON Transaction: remove succeeds, attach fails, compensation succeeds */
    ASSERT_EQ(tracker_db_remove("ULES00123"), 0);
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_ACTIVE);

    DetectedGameInfo info;
    memset(&info, 0, sizeof(info));
    info.is_identified = 1;
    strncpy(info.game_id, "ULES00123", sizeof(info.game_id) - 1);

    /* Simulate attach failure (e.g. failing to open journal) */
    mock_set_fail_open(1);
    int att_res = tracker_core_attach_game(&core, &info);
    mock_set_fail_open(0);
    ASSERT_TRUE(att_res != GDIARY_OK);

    /* Compensation: re-add to tracker.dat */
    int comp_res = tracker_db_add("ULES00123");
    ASSERT_EQ(comp_res, 0);
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_BLOCKED);

    /* 2. Double-fault scenario: remove succeeds, attach fails, compensation ALSO fails */
    ASSERT_EQ(tracker_db_remove("ULES00123"), 0);
    mock_set_fail_open(1);
    att_res = tracker_core_attach_game(&core, &info);
    mock_set_fail_open(0);
    ASSERT_TRUE(att_res != GDIARY_OK);

    mock_set_fail_write(1);
    comp_res = tracker_db_add("ULES00123");
    mock_set_fail_write(0);
    ASSERT_TRUE(comp_res != 0);

    /* Double fault: entering STORAGE_ERROR with dirty compensation needed */
    main_test_set_dirty_compensation(1);
    main_test_set_runtime_state(3 /* TRACKER_RUN_STATE_STORAGE_ERROR */);

    ASSERT_EQ(main_test_get_dirty_compensation(), 1);
    ASSERT_EQ(main_test_get_runtime_state(), 3);

    /* Recovery: when storage resolves, compensation retried and succeeds */
    int retry_comp = tracker_db_add("ULES00123");
    ASSERT_EQ(retry_comp, 0);
    main_test_set_dirty_compensation(0);
    main_test_set_runtime_state(1 /* TRACKER_RUN_STATE_DORMANT */);

    ASSERT_EQ(main_test_get_dirty_compensation(), 0);
    ASSERT_EQ(main_test_get_runtime_state(), 1);
    ASSERT_EQ((int)tracker_db_query("ULES00123"), (int)TRACKER_DB_STATE_BLOCKED);

    tracker_core_shutdown(&core);
}

static void test_tracker_db_boundary_lengths_and_coexistence(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");

    /* 1. Test 9 chars: ULUS10160 */
    ASSERT_EQ(tracker_db_add("ULUS10160"), 0);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ(tracker_db_remove("ULUS10160"), 0);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_ACTIVE);

    /* 2. Test 10 chars: ULUS-10160 */
    ASSERT_EQ(tracker_db_add("ULUS-10160"), 0);
    ASSERT_EQ((int)tracker_db_query("ULUS-10160"), (int)TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ(tracker_db_remove("ULUS-10160"), 0);
    ASSERT_EQ((int)tracker_db_query("ULUS-10160"), (int)TRACKER_DB_STATE_ACTIVE);

    /* 3. Test 11 chars: HBX608CBD9F (Homebrew real ID) */
    ASSERT_EQ(tracker_db_add("HBX608CBD9F"), 0);
    ASSERT_EQ((int)tracker_db_query("HBX608CBD9F"), (int)TRACKER_DB_STATE_BLOCKED);
    /* Verify byte layout in file: 16B header + 16B entry */
    ASSERT_EQ((int)mock_vfs_get_file_size("ms0:/PSP/COMMON/GameDiary/tracker.dat"), 32);
    u8 raw_entry[32];
    size_t out_sz = 0;
    mock_vfs_read_file("ms0:/PSP/COMMON/GameDiary/tracker.dat", raw_entry, sizeof(raw_entry), &out_sz);
    ASSERT_EQ(out_sz, 32U);
    ASSERT_EQ(memcmp(&raw_entry[16], "HBX608CBD9F\0\0\0\0\0", 16), 0);
    ASSERT_EQ(tracker_db_remove("HBX608CBD9F"), 0);
    ASSERT_EQ((int)tracker_db_query("HBX608CBD9F"), (int)TRACKER_DB_STATE_ACTIVE);

    /* 4. Test 15 chars: MAX_LEN_ID_1234 (maximum supported length with null byte) */
    ASSERT_EQ(tracker_db_add("MAX_LEN_ID_1234"), 0);
    ASSERT_EQ((int)tracker_db_query("MAX_LEN_ID_1234"), (int)TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ(tracker_db_remove("MAX_LEN_ID_1234"), 0);
    ASSERT_EQ((int)tracker_db_query("MAX_LEN_ID_1234"), (int)TRACKER_DB_STATE_ACTIVE);

    /* 5. Test 16 chars boundary: EXACT16_CHARS_!! must be rejected */
    ASSERT_EQ((int)tracker_db_query("EXACT16_CHARS_!!"), (int)TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_db_add("EXACT16_CHARS_!!"), (int)TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_db_remove("EXACT16_CHARS_!!"), (int)TRACKER_DB_ERR_INVALID_ARG);

    /* 6. Test 23 chars: TOOLONG_GAME_ID_1234567 must be rejected */
    ASSERT_EQ((int)tracker_db_query("TOOLONG_GAME_ID_1234567"), (int)TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_db_add("TOOLONG_GAME_ID_1234567"), (int)TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_db_remove("TOOLONG_GAME_ID_1234567"), (int)TRACKER_DB_ERR_INVALID_ARG);

    /* 7. Coexistence of the first three IDs (9, 10, 11 chars) and independent removal */
    mock_vfs_reset();
    ASSERT_EQ(tracker_db_add("ULUS10160"), 0);
    ASSERT_EQ(tracker_db_add("ULUS-10160"), 0);
    ASSERT_EQ(tracker_db_add("HBX608CBD9F"), 0);

    ASSERT_EQ((int)mock_vfs_get_file_size("ms0:/PSP/COMMON/GameDiary/tracker.dat"), 64);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ((int)tracker_db_query("ULUS-10160"), (int)TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ((int)tracker_db_query("HBX608CBD9F"), (int)TRACKER_DB_STATE_BLOCKED);

    /* Remove middle entry (10 chars: ULUS-10160) */
    ASSERT_EQ(tracker_db_remove("ULUS-10160"), 0);
    ASSERT_EQ((int)mock_vfs_get_file_size("ms0:/PSP/COMMON/GameDiary/tracker.dat"), 48);
    ASSERT_EQ((int)tracker_db_query("ULUS-10160"), (int)TRACKER_DB_STATE_ACTIVE);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ((int)tracker_db_query("HBX608CBD9F"), (int)TRACKER_DB_STATE_BLOCKED);

    /* Remove first entry (9 chars: ULUS10160) */
    ASSERT_EQ(tracker_db_remove("ULUS10160"), 0);
    ASSERT_EQ((int)mock_vfs_get_file_size("ms0:/PSP/COMMON/GameDiary/tracker.dat"), 32);
    ASSERT_EQ((int)tracker_db_query("ULUS10160"), (int)TRACKER_DB_STATE_ACTIVE);
    ASSERT_EQ((int)tracker_db_query("HBX608CBD9F"), (int)TRACKER_DB_STATE_BLOCKED);

    /* Remove homebrew entry (11 chars: HBX608CBD9F) */
    ASSERT_EQ(tracker_db_remove("HBX608CBD9F"), 0);
    ASSERT_EQ((int)mock_vfs_get_file_size("ms0:/PSP/COMMON/GameDiary/tracker.dat"), 16);
    ASSERT_EQ((int)tracker_db_query("HBX608CBD9F"), (int)TRACKER_DB_STATE_ACTIVE);
}

static void test_auto_osd_boot_and_load_state_reconciliation(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");

    u8 sfo[512];
    create_test_sfo(sfo, "ULES-00123", "Auto OSD Test Game", "UG");
    SceUID fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, sfo, sizeof(sfo));
    sceIoClose(fd);

    DetectedGameInfo info;
    memset(&info, 0, sizeof(info));
    ASSERT_EQ(game_detector_identify_from_memory(sfo, sizeof(sfo), &info), GDIARY_OK);
    ASSERT_TRUE(info.is_identified);

    TrackerCore *core = main_test_get_tracker();
    ASSERT_EQ(tracker_core_init(core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);

    /* 1. Boot ON: waits while OSD_HOOK_FAILED, shows ON exactly once when hook installs */
    osd_notification_init();
    osd_notification_test_reset_hook();
    main_test_set_dirty_compensation(0);
    main_test_set_load_state_osd_pending(0);
    main_test_set_runtime_state(0 /* ACTIVE */);
    main_test_set_boot_osd_pending(1);

    u32 last_tick = 1000;
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_FAILED, 1050, &last_tick);
    ASSERT_EQ(main_test_get_boot_osd_pending(), 1);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 0U); /* Not started while unhooked */

    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 1100, &last_tick);
    ASSERT_EQ(main_test_get_boot_osd_pending(), 0);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 1U);
    ASSERT_EQ(osd_notification_test_get_is_on(), 1);

    /* Second tick does NOT re-fire boot notification */
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 1150, &last_tick);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 1U);

    /* 2. Boot OFF: shows OFF once */
    osd_notification_init();
    main_test_set_runtime_state(1 /* DORMANT */);
    tracker_core_reconcile_force_pause(core);
    main_test_set_boot_osd_pending(1);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 1200, &last_tick);
    ASSERT_EQ(main_test_get_boot_osd_pending(), 0);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 1U);
    ASSERT_EQ(osd_notification_test_get_is_on(), 0);

    /* 3. Boot SAFE_DORMANT / STORAGE_ERROR: shows explicit error banner (never false ON or normal OFF) */
    osd_notification_init();
    main_test_set_error_cause(1 /* STORAGE_CORRUPT */);
    main_test_set_runtime_state(2 /* SAFE_DORMANT */);
    main_test_set_boot_osd_pending(1);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 1250, &last_tick);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 1U);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Corrupt");
    main_test_set_error_cause(2 /* STORAGE_IO */);
    main_test_set_runtime_state(3 /* STORAGE_ERROR */);
    main_test_set_boot_osd_pending(1);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 1300, &last_tick);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 2U);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Error");
    main_test_set_error_cause(0);

    /* 4. Load State scenario A: Save State OFF + Disk OFF -> shows OFF */
    ASSERT_EQ(tracker_db_add("ULES00123"), 0);
    osd_notification_init();
    main_test_set_runtime_state(1 /* DORMANT from Save State */);
    tracker_core_reconcile_force_pause(core);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_RECOVERED, 2000, &last_tick);
    ASSERT_EQ(main_test_get_runtime_state(), 1);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 1U);
    ASSERT_EQ(osd_notification_test_get_is_on(), 0);

    /* 5. Load State scenario B: Save State ON + Disk OFF -> reconciles to DORMANT BEFORE showing OFF */
    ASSERT_EQ(tracker_core_attach_game(core, &info), GDIARY_OK);
    main_test_set_runtime_state(0 /* ACTIVE from Save State */);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_RECOVERED, 3000, &last_tick);
    ASSERT_EQ(main_test_get_runtime_state(), 1 /* DORMANT */);
    ASSERT_EQ(core->is_paused, 1);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 2U);
    ASSERT_EQ(osd_notification_test_get_is_on(), 0);

    /* 6. Load State scenario C: Save State OFF + Disk ON -> reconciles to ACTIVE BEFORE showing ON */
    ASSERT_EQ(tracker_db_remove("ULES00123"), 0);
    main_test_set_runtime_state(1 /* DORMANT from Save State */);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_RECOVERED, 4000, &last_tick);
    ASSERT_EQ(main_test_get_runtime_state(), 0 /* ACTIVE */);
    ASSERT_EQ(core->is_paused, 0);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 3U);
    ASSERT_EQ(osd_notification_test_get_is_on(), 1);

    /* 7. Load State scenario D: Save State ON + Disk ON (+ 3 consecutive loads) -> each fires ON */
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_RECOVERED, 4500, &last_tick);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 4U);
    ASSERT_EQ(osd_notification_test_get_is_on(), 1);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_RECOVERED, 5000, &last_tick);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 5U);
    ASSERT_EQ(osd_notification_test_get_is_on(), 1);

    /* 8. Load State while tracker.dat corrupt -> reconciles to SAFE_DORMANT, shows Storage Corrupt */
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/tracker.dat", "CORRUPT!", 8);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_RECOVERED, 6000, &last_tick);
    ASSERT_EQ(main_test_get_runtime_state(), 2 /* SAFE_DORMANT */);
    ASSERT_EQ(core->is_paused, 1);
    ASSERT_EQ(osd_notification_test_get_seq_id(), 6U);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Corrupt");
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    tracker_core_shutdown(core);
}

static void stage_sfo_on_disc0(const char *raw_id, const char *title) {
    u8 sfo[512];
    create_test_sfo(sfo, raw_id, title, "UG");
    SceUID fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    ASSERT_TRUE(fd >= 0);
    sceIoWrite(fd, sfo, sizeof(sfo));
    sceIoClose(fd);
}

static u32 sum_journal_seconds(const char *jrn_path) {
    u32 total = 0;
    u8 buf[2048];
    size_t sz = 0;
    if (mock_vfs_read_file(jrn_path, buf, sizeof(buf), &sz) != 0) return 0;
    for (size_t off = 0; off + 64 <= sz; off += 64) {
        JournalRecordV2 rec;
        if (journal_record_v2_unpack(&buf[off], &rec) == GDIARY_OK) {
            total += rec.slice_duration_s;
        }
    }
    return total;
}

static void test_b2_runtime_switch_a_b_a_and_session_uniqueness(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", "1", 1);
    mock_set_simulated_mtime("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", 2026, 11, 26, 12, 0, 0);

    stage_sfo_on_disc0("ULUS-10160", "GTA Vice City Stories");
    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);

    TrackerCore *core = main_test_get_tracker();
    ASSERT_EQ(tracker_core_init(core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);
    main_test_set_runtime_state(0 /* ACTIVE */);
    u32 init_nonce = core->session_ctx.run_nonce;
    ASSERT_EQ(core->session_ctx.session_id, 1ULL);

    GameProbeFingerprint fp;
    DetectedGameInfo cand;
    memset(&fp, 0, sizeof(fp));
    memset(&cand, 0, sizeof(cand));
    int hits = 0;
    u32 last_tick = 1000;

    /* T-B2-14: Repeated polling without change stays on A */
    for (int i = 0; i < 4; i++) {
        ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 1100 + (u32)i * 500, &last_tick), 0);
        ASSERT_EQ(hits, 0);
        ASSERT_STR_EQ(info.game_id, "ULUS10160");
    }

    /* Play A for 15s (T-B2-13: before first 30s flush) */
    u64 sim_tick = 1000000ULL;
    for (int t = 1; t <= 16; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", 2026, 11, 26, 12, 0, (u8)t);
        ASSERT_EQ(tracker_core_tick(core), GDIARY_OK);
    }
    ASSERT_EQ(core->slice_accumulated_credited_s, 15U);

    /* T-B2-01 / T-B2-03: Switch disc0 to Game B */
    stage_sfo_on_disc0("ULES-00123", "Game B");
    /* 1st probe: candidate only */
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 20000, &last_tick), 0);
    ASSERT_EQ(hits, 1);
    ASSERT_STR_EQ(info.game_id, "ULUS10160");
    /* 2nd consecutive probe: confirms switch A -> B */
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 20500, &last_tick), 1);
    ASSERT_EQ(hits, 0);
    ASSERT_STR_EQ(info.game_id, "ULES00123");
    ASSERT_STR_EQ(core->current_disc_id, "ULES00123");
    /* T-B2-10: New session_id=2, run_nonce preserved, B1 not triggered */
    ASSERT_EQ(core->session_ctx.session_id, 2ULL);
    ASSERT_EQ(core->session_ctx.run_nonce, init_nonce);
    ASSERT_EQ(session_manager_is_restored_from_different_run(&core->session_ctx), 0);
    ASSERT_EQ(core->session_accumulated_credited_s, 0ULL);
    /* T-B2-07: A's 15s flushed to jrn_ULUS10160.dat */
    ASSERT_EQ(sum_journal_seconds("ms0:/PSP/COMMON/GameDiary/db/journals/jrn_ULUS10160.dat"), 15U);

    /* Play B for 35s (T-B2-09: time of B not credited to A) */
    for (int t = 17; t <= 52; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", 2026, 11, 26, 12, 0, (u8)t);
        ASSERT_EQ(tracker_core_tick(core), GDIARY_OK);
    }
    ASSERT_EQ(sum_journal_seconds("ms0:/PSP/COMMON/GameDiary/db/journals/jrn_ULUS10160.dat"), 15U);

    /* T-B2-06: Switch B -> A */
    stage_sfo_on_disc0("ULUS-10160", "GTA Vice City Stories");
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 60000, &last_tick), 0);
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 60500, &last_tick), 1);
    ASSERT_STR_EQ(info.game_id, "ULUS10160");
    ASSERT_EQ(core->session_ctx.session_id, 3ULL);
    ASSERT_EQ(core->session_ctx.run_nonce, init_nonce);
    ASSERT_EQ(sum_journal_seconds("ms0:/PSP/COMMON/GameDiary/db/journals/jrn_ULES00123.dat"), 35U);

    /* Play A2 for 35s and shutdown cleanly */
    for (int t = 0; t <= 35; t++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", 2026, 11, 26, 12, 1, (u8)t);
        ASSERT_EQ(tracker_core_tick(core), GDIARY_OK);
    }
    ASSERT_EQ(tracker_core_shutdown(core), GDIARY_OK);

    /* T-B2-08: 3 distinct sessions consolidated (A1=15s, B1=35s, A2=35s => 36 bytes) */
    ASSERT_EQ((size_t)mock_vfs_get_file_size("ms0:/PSP/COMMON/GameDiary/db/sessions.dat"), 36U);
}

static void test_b2_transient_empty_and_spurious_loading_hysteresis(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", "1", 1);
    stage_sfo_on_disc0("ULUS-10160", "Game A");
    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);

    TrackerCore *core = main_test_get_tracker();
    ASSERT_EQ(tracker_core_init(core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);
    main_test_set_runtime_state(0);

    GameProbeFingerprint fp;
    DetectedGameInfo cand;
    memset(&fp, 0, sizeof(fp));
    memset(&cand, 0, sizeof(cand));
    int hits = 0;
    u32 last_tick = 1000;

    /* Baseline poll */
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 1000, &last_tick), 0);

    /* T-B2-04: Transiently missing PARAM.SFO must NOT switch or close A */
    sceIoRemove("disc0:/PSP_GAME/PARAM.SFO");
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 1500, &last_tick), 0);
    ASSERT_EQ(hits, 0);
    ASSERT_STR_EQ(info.game_id, "ULUS10160");
    ASSERT_EQ(core->is_game_active, 1);

    /* T-B2-05: Spurious 1-sample change to B followed by return to A must NOT switch */
    stage_sfo_on_disc0("ULES-00123", "Spurious B");
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 2000, &last_tick), 0);
    ASSERT_EQ(hits, 1);
    stage_sfo_on_disc0("ULUS-10160", "Game A");
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 2500, &last_tick), 0);
    ASSERT_EQ(hits, 0);
    ASSERT_STR_EQ(info.game_id, "ULUS10160");
    ASSERT_EQ(core->session_ctx.session_id, 1ULL);

    tracker_core_shutdown(core);
}

static void test_b2_load_state_other_game_blocked_to_allowed_and_io_fail(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", "1", 1);
    ASSERT_EQ(tracker_db_add("ULES00123"), 0); /* Game B blocked */

    stage_sfo_on_disc0("ULUS-10160", "Game A");
    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);

    TrackerCore *core = main_test_get_tracker();
    ASSERT_EQ(tracker_core_init(core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);
    main_test_set_runtime_state(0);

    GameProbeFingerprint fp;
    DetectedGameInfo cand;
    memset(&fp, 0, sizeof(fp));
    memset(&cand, 0, sizeof(cand));
    int hits = 0;
    u32 last_tick = 1000;

    /* T-B2-02 + T-B2-11: Load State / switch to blocked Game B */
    stage_sfo_on_disc0("ULES-00123", "Blocked B");
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_RECOVERED, 2000, &last_tick);
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 2100, &last_tick), 0);
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 2600, &last_tick), 1);
    ASSERT_STR_EQ(info.game_id, "ULES00123");
    ASSERT_EQ(main_test_get_runtime_state(), 1 /* DORMANT */);
    ASSERT_EQ(core->is_paused, 1);
    ASSERT_EQ(core->is_game_active, 0);

    /* T-B2-11: Switch from blocked B (DORMANT) to allowed Game C */
    stage_sfo_on_disc0("UCUS-98632", "Allowed C");
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 3000, &last_tick), 0);
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 3500, &last_tick), 1);
    ASSERT_STR_EQ(info.game_id, "UCUS98632");
    ASSERT_EQ(main_test_get_runtime_state(), 0 /* ACTIVE */);
    ASSERT_EQ(core->is_paused, 0);
    ASSERT_EQ(core->is_game_active, 1);

    /* T-B2-12: Storage error during switch to Game D -> enters SAFE_DORMANT, never credits under C */
    stage_sfo_on_disc0("NPUG-80001", "Game D");
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 4000, &last_tick), 0);
    /* Fail writes during switch (games.tmp / session_counter.tmp) -> SAFE_DORMANT */
    mock_set_fail_write(10);
    ASSERT_EQ(main_test_poll_and_switch_game(&info, &fp, &cand, &hits, 1, 4500, &last_tick), 1);
    mock_set_fail_write(0);
    ASSERT_EQ(main_test_get_runtime_state(), 2 /* SAFE_DORMANT */);
    ASSERT_EQ(core->is_game_active, 0);
    ASSERT_EQ(core->is_paused, 1);

    tracker_core_shutdown(core);
}

static void test_b9_main_osd_error_and_boot_integration(void) {
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", "1", 1);
    osd_notification_init();
    osd_notification_test_reset_hook();

    stage_sfo_on_disc0("ULES-00123", "B9 Toggle Test");
    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);

    TrackerCore *core = main_test_get_tracker();
    ASSERT_EQ(tracker_core_init(core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);
    main_test_set_error_cause(0);
    main_test_set_dirty_compensation(0);

    /* 1 & 2 & 10: Boot ACTIVE -> Normal Toggle ON->OFF -> Normal Toggle OFF->ON (no duplicates) */
    main_test_evaluate_boot_state(&info);
    ASSERT_EQ(main_test_get_runtime_state(), 0 /* ACTIVE */);
    ASSERT_EQ(main_test_get_boot_osd_pending(), 1);

    u32 last_tick = 1000;
    osd_notification_install_hook();
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 1100, &last_tick);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary Tracker ON");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 0);
    u32 seq_after_boot = osd_notification_test_get_seq_id();

    /* Second tick without state change must NOT duplicate notification */
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 1200, &last_tick);
    ASSERT_EQ(osd_notification_test_get_seq_id(), seq_after_boot);

    /* Normal Toggle ON -> OFF */
    main_test_handle_hotkey_toggle(&info);
    ASSERT_EQ(main_test_get_runtime_state(), 1 /* DORMANT */);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary Tracker OFF");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 0);
    ASSERT_EQ(osd_notification_test_get_seq_id(), seq_after_boot + 1U);

    /* Normal Toggle OFF -> ON */
    main_test_handle_hotkey_toggle(&info);
    ASSERT_EQ(main_test_get_runtime_state(), 0 /* ACTIVE */);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary Tracker ON");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 200);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 0);
    ASSERT_EQ(osd_notification_test_get_seq_id(), seq_after_boot + 2U);

    /* 3. TRACKER_DB_ERR_CORRUPT during Toggle ON -> OFF preserves ACTIVE and shows Storage Corrupt */
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/tracker.dat", "BAD!", 4);
    main_test_handle_hotkey_toggle(&info);
    ASSERT_EQ(main_test_get_runtime_state(), 0 /* ACTIVE preserved */);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Corrupt");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 244);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    /* 4. TRACKER_DB_ERR_IO during Toggle ON -> OFF preserves ACTIVE and shows Storage Error */
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/tracker.dat");
    mock_set_fail_write(1);
    main_test_handle_hotkey_toggle(&info);
    mock_set_fail_write(0);
    ASSERT_EQ(main_test_get_runtime_state(), 0 /* ACTIVE preserved */);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Error");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 228);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    /* 5. Failure of tracker_core_attach_game() during Toggle OFF -> ON compensates and shows Attach Failed */
    main_test_handle_hotkey_toggle(&info); /* ACTIVE -> DORMANT cleanly */
    ASSERT_EQ(main_test_get_runtime_state(), 1 /* DORMANT */);
    info.is_identified = 0; /* tracker_db_remove succeeds, tracker_core_attach_game fails, compensation succeeds */
    main_test_handle_hotkey_toggle(&info);
    info.is_identified = 1;
    ASSERT_EQ(main_test_get_runtime_state(), 1 /* DORMANT compensated */);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Attach Failed");
    ASSERT_EQ(osd_notification_test_get_banner_width(), 228);
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    tracker_core_shutdown(core);

    /* 6. Boot in SAFE_DORMANT due to TRACKER_DB_ERR_CORRUPT -> shows Storage Corrupt once */
    mock_vfs_reset();
    tracker_db_set_path("ms0:/PSP/COMMON/GameDiary/tracker.dat");
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/.clock_anchor.tmp", "1", 1);
    stage_sfo_on_disc0("ULES-00123", "B9 Boot Corrupt");
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(tracker_core_init(core, TEST_DB_DIR, TEST_JRN_DIR), GDIARY_OK);
    osd_notification_init();
    osd_notification_install_hook();
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/tracker.dat", "CORRUPT", 7);

    main_test_evaluate_boot_state(&info);
    ASSERT_EQ(main_test_get_runtime_state(), 2 /* SAFE_DORMANT */);
    ASSERT_EQ(main_test_get_boot_osd_pending(), 1);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 2000, &last_tick);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Corrupt");
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);
    ASSERT_EQ(main_test_get_boot_osd_pending(), 0);
    u32 seq_corrupt = osd_notification_test_get_seq_id();
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 2100, &last_tick);
    ASSERT_EQ(osd_notification_test_get_seq_id(), seq_corrupt); /* No duplicate */
    /* Hotkey in SAFE_DORMANT must also show Storage Corrupt, never Tracker OFF */
    main_test_handle_hotkey_toggle(&info);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Corrupt");

    /* 7. Boot in SAFE_DORMANT due to TRACKER_DB_ERR_IO -> shows Storage Error once */
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/tracker.dat", "TRAK", 4);
    mock_set_fail_read(1);
    main_test_evaluate_boot_state(&info);
    mock_set_fail_read(0);
    ASSERT_EQ(main_test_get_runtime_state(), 2 /* SAFE_DORMANT */);
    ASSERT_EQ(main_test_get_boot_osd_pending(), 1);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 3000, &last_tick);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Storage Error");
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    /* 8. Boot in SAFE_DORMANT due to attach failure -> shows Attach Failed once */
    sceIoRemove("ms0:/PSP/COMMON/GameDiary/tracker.dat");
    info.is_identified = 0;
    main_test_evaluate_boot_state(&info);
    info.is_identified = 1;
    ASSERT_EQ(main_test_get_runtime_state(), 2 /* SAFE_DORMANT */);
    ASSERT_EQ(main_test_get_boot_osd_pending(), 1);
    main_test_process_hook_and_auto_osd(&info, OSD_HOOK_INSTALLED, 4000, &last_tick);
    ASSERT_STR_EQ(osd_notification_test_get_text(), "GameDiary - Attach Failed");
    ASSERT_EQ(osd_notification_test_is_error_banner(), 1);

    tracker_core_shutdown(core);
}

TEST_CASE(test_tracker_db_io_errors_and_corruption) {
    mock_vfs_reset();

    /* tracker_db_set_path(NULL) restores default and tracker_db_get_path() returns it */
    tracker_db_set_path("ms0:/custom_tracker.dat");
    ASSERT_STR_EQ(tracker_db_get_path(), "ms0:/custom_tracker.dat");
    tracker_db_set_path(NULL);
    ASSERT_STR_EQ(tracker_db_get_path(), TRACKER_DB_DEFAULT_PATH);

    /* tracker_db_contains() when absent -> 0, when blocked -> 1 */
    ASSERT_EQ(tracker_db_contains("ULUS10160"), 0);
    ASSERT_EQ(tracker_db_add("ULUS10160"), 0);
    ASSERT_EQ(tracker_db_contains("ULUS10160"), 1);

    /* Corrupt tracker.dat: smaller than header */
    mock_vfs_write_file(TRACKER_DB_DEFAULT_PATH, "TINY", 4);
    ASSERT_EQ(tracker_db_query("ULUS10160"), TRACKER_DB_ERR_CORRUPT);

    /* Corrupt tracker.dat: misaligned entry bytes */
    TrackerHeader hdr;
    hdr.magic = TRACKER_MAGIC;
    hdr.version = TRACKER_DB_VERSION;
    hdr.entry_count = 1;
    hdr.reserved = 0;
    u8 misaligned[sizeof(TrackerHeader) + 5];
    memcpy(misaligned, &hdr, sizeof(hdr));
    memset(misaligned + sizeof(hdr), 0, 5);
    mock_vfs_write_file(TRACKER_DB_DEFAULT_PATH, misaligned, sizeof(misaligned));
    ASSERT_EQ(tracker_db_query("ULUS10160"), TRACKER_DB_ERR_CORRUPT);

    /* Corrupt tracker.dat: entry_count mismatch */
    u8 mismatch[sizeof(TrackerHeader) + sizeof(TrackerEntry)];
    hdr.entry_count = 99;
    memcpy(mismatch, &hdr, sizeof(hdr));
    memset(mismatch + sizeof(hdr), 0, sizeof(TrackerEntry));
    mock_vfs_write_file(TRACKER_DB_DEFAULT_PATH, mismatch, sizeof(mismatch));
    ASSERT_EQ(tracker_db_query("ULUS10160"), TRACKER_DB_ERR_CORRUPT);

    /* I/O failures on query: lseek fail & read fail */
    mock_vfs_reset();
    ASSERT_EQ(tracker_db_add("ULUS10160"), 0);
    mock_set_fail_lseek(1);
    ASSERT_EQ(tracker_db_query("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_read(1);
    ASSERT_EQ(tracker_db_query("ULUS10160"), TRACKER_DB_ERR_IO);

    /* tracker_db_add I/O failures on new file creation */
    mock_vfs_reset();
    mock_set_fail_open_skip(1, 1); /* query sees NOT_FOUND, .tmp open fails */
    ASSERT_EQ(tracker_db_add("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_write(1);
    ASSERT_EQ(tracker_db_add("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_write_skip(1, 1); /* fail entry write after header */
    ASSERT_EQ(tracker_db_add("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_rename(1);
    ASSERT_EQ(tracker_db_add("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_rename(0);

    /* tracker_db_add I/O failures on existing file append */
    mock_vfs_reset();
    ASSERT_EQ(tracker_db_add("ULUS10160"), 0);
    mock_set_fail_open_skip(1, 1); /* query succeeds, append open fails */
    ASSERT_EQ(tracker_db_add("ULUS10161"), TRACKER_DB_ERR_IO);
    mock_set_fail_write(1); /* entry append write fails */
    ASSERT_EQ(tracker_db_add("ULUS10161"), TRACKER_DB_ERR_IO);
    mock_set_fail_write_skip(1, 1); /* entry append ok, entry_count update write fails */
    ASSERT_EQ(tracker_db_add("ULUS10161"), TRACKER_DB_ERR_IO);

    /* tracker_db_remove I/O failures */
    mock_vfs_reset();
    ASSERT_EQ(tracker_db_add("ULUS10160"), 0);
    ASSERT_EQ(tracker_db_add("ULUS10161"), 0);
    mock_set_fail_open_skip(1, 1); /* query succeeds, remove open fails */
    ASSERT_EQ(tracker_db_remove("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_open_skip(2, 1); /* remove .tmp open fails */
    ASSERT_EQ(tracker_db_remove("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_write(1); /* .tmp header write fails */
    ASSERT_EQ(tracker_db_remove("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_write_skip(1, 1); /* .tmp entry copy write fails */
    ASSERT_EQ(tracker_db_remove("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_rename(1);
    ASSERT_EQ(tracker_db_remove("ULUS10160"), TRACKER_DB_ERR_IO);
    mock_set_fail_rename(0);

    /* NULL/empty args on add/remove */
    ASSERT_EQ(tracker_db_add(NULL), TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_db_remove(NULL), TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_db_add(""), TRACKER_DB_ERR_INVALID_ARG);
    ASSERT_EQ(tracker_db_remove(""), TRACKER_DB_ERR_INVALID_ARG);

    /* Multi-chunk (>64 entries) query & remove exercises chunk loop and EOF break */
    mock_vfs_reset();
    for (int i = 0; i < 66; i++) {
        char gid[16];
        snprintf(gid, sizeof(gid), "TEST%05d", i);
        ASSERT_EQ(tracker_db_add(gid), 0);
    }
    ASSERT_EQ(tracker_db_query("TEST00065"), TRACKER_DB_STATE_BLOCKED);
    ASSERT_EQ(tracker_db_query("NOTFOUND1"), TRACKER_DB_STATE_ACTIVE);
    /* Idempotent add when already blocked (L336) & remove when already active (L362) */
    ASSERT_EQ(tracker_db_add("TEST00065"), 0);
    ASSERT_EQ(tracker_db_remove("NOTFOUND1"), 0);
    /* Fail final out_hdr count update in rewrite_db_without_entry (L312-314) */
    mock_set_fail_write_skip(66, 1);
    ASSERT_EQ(tracker_db_remove("TEST00000"), TRACKER_DB_ERR_IO);
    mock_set_fail_write(0);
    ASSERT_EQ(tracker_db_remove("TEST00000"), 0);
    ASSERT_EQ(tracker_db_query("TEST00000"), TRACKER_DB_STATE_ACTIVE);

    /* Mid-stream read failures inside tracker_db_add & rewrite_db_without_entry (L203-204, L244-245, L276-279) */
    extern void mock_set_fail_read_skip(int skip, int count);
    mock_set_fail_read_skip(2, 1); /* query reads header+chunk, add's header read fails */
    ASSERT_EQ(tracker_db_add("READFAIL1"), TRACKER_DB_ERR_IO);
    mock_set_fail_read_skip(2, 1); /* query reads header+chunk, rewrite's in_hdr read fails */
    ASSERT_EQ(tracker_db_remove("TEST00001"), TRACKER_DB_ERR_IO);
    mock_set_fail_read_skip(3, 1); /* query reads header+chunk, rewrite reads in_hdr, chunk read fails */
    ASSERT_EQ(tracker_db_remove("TEST00001"), TRACKER_DB_ERR_IO);
    mock_set_fail_read_skip(0, 0);
}

void run_test_tracker_toggle(void) {
    RUN_TEST(test_toggle_persistence_and_preservation);
    RUN_TEST(test_toggle_write_failure_safety);
    RUN_TEST(test_tracker_no_playtime_credited_while_off);
    RUN_TEST(test_tracker_resumption_no_retroactive_credit);
    RUN_TEST(test_tracker_no_duplicate_sessions);
    RUN_TEST(test_plugin_dat_legacy_layout_and_roundtrip_preservation);
    RUN_TEST(test_tracker_db_tri_state_queries);
    RUN_TEST(test_tracker_db_per_game_independence);
    RUN_TEST(test_tracker_core_reconcile_force_pause_zero_io);
    RUN_TEST(test_per_game_legacy_migration_from_plugin_dat);
    RUN_TEST(test_tracker_transactional_rollback_and_compensation);
    RUN_TEST(test_tracker_db_boundary_lengths_and_coexistence);
    RUN_TEST(test_auto_osd_boot_and_load_state_reconciliation);
    RUN_TEST(test_b2_runtime_switch_a_b_a_and_session_uniqueness);
    RUN_TEST(test_b2_transient_empty_and_spurious_loading_hysteresis);
    RUN_TEST(test_b2_load_state_other_game_blocked_to_allowed_and_io_fail);
    RUN_TEST(test_b9_main_osd_error_and_boot_integration);
    RUN_TEST(test_tracker_db_io_errors_and_corruption);
}
