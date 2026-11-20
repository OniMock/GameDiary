/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Game Detector Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "game_detector.h"
#include "mock_pspkernel.h"
#include "journal_serialization.h"

static size_t build_synthetic_sfo(u8 *out_buf, const char *disc_id, const char *title, const char *category) {
    memset(out_buf, 0, 1024);

    /* Magic "\0PSF" */
    out_buf[0] = 0x00;
    out_buf[1] = 'P';
    out_buf[2] = 'S';
    out_buf[3] = 'F';

    /* Version 1.1 */
    put_le32(&out_buf[4], 0x00000101);

    u32 count = 3;
    u32 header_size = 20;
    u32 entries_size = count * 16;
    u32 key_ofs = header_size + entries_size;

    put_le32(&out_buf[8], key_ofs);
    put_le32(&out_buf[16], count);

    /* Keys */
    const char *k0 = "DISC_ID";
    const char *k1 = "TITLE";
    const char *k2 = "CATEGORY";

    u32 k0_len = strlen(k0) + 1;
    u32 k1_len = strlen(k1) + 1;
    u32 k2_len = strlen(k2) + 1;

    u32 keys_total = k0_len + k1_len + k2_len;
    u32 data_ofs = key_ofs + keys_total;
    /* 4-byte align data_ofs */
    while (data_ofs % 4 != 0) data_ofs++;

    put_le32(&out_buf[12], data_ofs);

    /* Copy keys */
    memcpy(&out_buf[key_ofs], k0, k0_len);
    memcpy(&out_buf[key_ofs + k0_len], k1, k1_len);
    memcpy(&out_buf[key_ofs + k0_len + k1_len], k2, k2_len);

    /* Data */
    u32 d0_len = strlen(disc_id) + 1;
    u32 d1_len = strlen(title) + 1;
    u32 d2_len = strlen(category) + 1;

    u32 d0_ofs = 0;
    u32 d1_ofs = d0_len;
    while (d1_ofs % 4 != 0) d1_ofs++;
    u32 d2_ofs = d1_ofs + d1_len;
    while (d2_ofs % 4 != 0) d2_ofs++;

    memcpy(&out_buf[data_ofs + d0_ofs], disc_id, d0_len);
    memcpy(&out_buf[data_ofs + d1_ofs], title, d1_len);
    memcpy(&out_buf[data_ofs + d2_ofs], category, d2_len);

    /* Write entry descriptors */
    /* Entry 0: DISC_ID */
    u32 e0 = header_size;
    put_le16(&out_buf[e0], 0); /* key ofs */
    put_le16(&out_buf[e0 + 2], 0x0204);
    put_le32(&out_buf[e0 + 4], d0_len);
    put_le32(&out_buf[e0 + 8], 16);
    put_le32(&out_buf[e0 + 12], d0_ofs);

    /* Entry 1: TITLE */
    u32 e1 = header_size + 16;
    put_le16(&out_buf[e1], (u16)k0_len);
    put_le16(&out_buf[e1 + 2], 0x0204);
    put_le32(&out_buf[e1 + 4], d1_len);
    put_le32(&out_buf[e1 + 8], 64);
    put_le32(&out_buf[e1 + 12], d1_ofs);

    /* Entry 2: CATEGORY */
    u32 e2 = header_size + 32;
    put_le16(&out_buf[e2], (u16)(k0_len + k1_len));
    put_le16(&out_buf[e2 + 2], 0x0204);
    put_le32(&out_buf[e2 + 4], d2_len);
    put_le32(&out_buf[e2 + 8], 8);
    put_le32(&out_buf[e2 + 12], d2_ofs);

    return data_ofs + d2_ofs + d2_len;
}

TEST_CASE(test_game_detector_normalize_and_uid) {
    char norm[32];
    game_detector_normalize_id("ULUS-10160", norm, sizeof(norm));
    ASSERT_STR_EQ(norm, "ULUS10160");

    game_detector_normalize_id("  ules - 00123 ", norm, sizeof(norm));
    ASSERT_STR_EQ(norm, "ULES00123");

    game_detector_normalize_id(NULL, norm, sizeof(norm));
    ASSERT_STR_EQ(norm, "UNKNOWN");

    u32 uid1 = game_detector_calc_uid("ULUS10160");
    u32 uid2 = game_detector_calc_uid("ULUS10160");
    ASSERT_EQ(uid1, uid2);
    ASSERT_TRUE(uid1 > 0);

    ASSERT_EQ(game_detector_calc_uid(NULL), 0);
}

TEST_CASE(test_game_detector_parse_memory) {
    game_detector_init();

    u8 sfo_buf[1024];
    size_t sz = build_synthetic_sfo(sfo_buf, "ULUS-10160", "Grand Theft Auto", "UG");

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_memory(sfo_buf, sz, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_STR_EQ(info.game_id, "ULUS10160");
    ASSERT_STR_EQ(info.raw_game_id, "ULUS-10160");
    ASSERT_STR_EQ(info.game_title, "Grand Theft Auto");
    ASSERT_STR_EQ(info.category, "UG");
    ASSERT_TRUE(info.game_uid > 0);

    /* Truncated buffer */
    ASSERT_EQ(game_detector_identify_from_memory(sfo_buf, 10, &info), GDIARY_ERR_INVALID_ARG);

    /* Corrupted magic */
    sfo_buf[0] = 0xFF;
    ASSERT_EQ(game_detector_identify_from_memory(sfo_buf, sz, &info), GDIARY_ERR_CORRUPT);

    /* Corrupted key offset */
    sz = build_synthetic_sfo(sfo_buf, "ULUS-10160", "Grand Theft Auto", "UG");
    put_le32(&sfo_buf[8], 9999);
    ASSERT_EQ(game_detector_identify_from_memory(sfo_buf, sz, &info), GDIARY_ERR_CORRUPT);

    /* Corrupted descriptor offsets resulting in missing DISC_ID and TITLE */
    sz = build_synthetic_sfo(sfo_buf, "ULUS-10160", "Grand Theft Auto", "UG");
    put_le16(&sfo_buf[20], 9999); /* Corrupt DISC_ID entry key_ofs */
    put_le16(&sfo_buf[36], 9999); /* Corrupt TITLE entry key_ofs */
    ASSERT_EQ(game_detector_identify_from_memory(sfo_buf, sz, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 0);
    ASSERT_STR_EQ(info.game_id, "UNKNOWN00000");
    ASSERT_STR_EQ(info.game_title, "Unknown Game");

    /* Null args */
    ASSERT_EQ(game_detector_identify_from_memory(NULL, sz, &info), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(game_detector_identify_from_memory(sfo_buf, sz, NULL), GDIARY_ERR_INVALID_ARG);
}

TEST_CASE(test_game_detector_identify_from_file) {
    mock_vfs_reset();

    DetectedGameInfo info;
    /* File not found */
    ASSERT_EQ(game_detector_identify_from_file("disc0:/PSP_GAME/PARAM.SFO", &info), GDIARY_ERR_NOT_FOUND);
    ASSERT_EQ(info.is_identified, 0);

    /* Write valid SFO into VFS */
    u8 sfo_buf[1024];
    size_t sz = build_synthetic_sfo(sfo_buf, "UCUS-98645", "God of War", "UG");
    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", sfo_buf, sz);

    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_STR_EQ(info.game_id, "UCUS98645");
    ASSERT_STR_EQ(info.game_title, "God of War");

    /* Truncated file in VFS */
    mock_vfs_write_file("disc0:/corrupt.sfo", "short", 5);
    ASSERT_EQ(game_detector_identify_from_file("disc0:/corrupt.sfo", &info), GDIARY_ERR_CORRUPT);

    ASSERT_EQ(game_detector_identify_from_file(NULL, NULL), GDIARY_ERR_INVALID_ARG);
}

static size_t build_synthetic_pbp(u8 *out_buf, const char *disc_id, const char *title, const char *category) {
    u8 sfo_buf[1024];
    size_t sfo_sz = build_synthetic_sfo(sfo_buf, disc_id, title, category);

    memset(out_buf, 0, 4096);
    /* Magic "\0PBP" */
    out_buf[0] = 0x00;
    out_buf[1] = 'P';
    out_buf[2] = 'B';
    out_buf[3] = 'P';
    /* Version 1.0 */
    put_le32(&out_buf[4], 0x00010000);

    u32 sfo_ofs = 40;
    u32 icon0_ofs = sfo_ofs + sfo_sz;
    while (icon0_ofs % 4 != 0) icon0_ofs++;

    /* Put fake PNG header at icon0 */
    u8 png_sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    memcpy(&out_buf[icon0_ofs], png_sig, 8);
    u32 icon1_ofs = icon0_ofs + 16;
    u32 pic0_ofs = icon1_ofs;
    u32 pic1_ofs = icon1_ofs;
    u32 snd0_ofs = icon1_ofs;
    u32 elf_ofs = icon1_ofs;
    u32 psar_ofs = elf_ofs + 32;

    put_le32(&out_buf[8], sfo_ofs);
    put_le32(&out_buf[12], icon0_ofs);
    put_le32(&out_buf[16], icon1_ofs);
    put_le32(&out_buf[20], pic0_ofs);
    put_le32(&out_buf[24], pic1_ofs);
    put_le32(&out_buf[28], snd0_ofs);
    put_le32(&out_buf[32], elf_ofs);
    put_le32(&out_buf[36], psar_ofs);

    memcpy(&out_buf[sfo_ofs], sfo_buf, sfo_sz);
    return psar_ofs;
}

TEST_CASE(test_game_detector_pbp_and_homebrew_parity) {
    mock_vfs_reset();

    /* Scenario 1: SDLPoP-PSP (TITLE="Prince of Persia", DISC_ID="UCJS10041", CATEGORY="MG") */
    u8 pbp_buf[4096];
    size_t pbp_sz = build_synthetic_pbp(pbp_buf, "UCJS10041", "Prince of Persia", "MG");
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, pbp_sz);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/EBOOT.PBP", &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    /* Parity: UCJS10041 must be rejected and DJB2 hash of "princeofpersia" produces HBX608CBD9F */
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
    ASSERT_STR_EQ(info.game_title, "Prince of Persia");
    ASSERT_STR_EQ(info.category, "MG");
    ASSERT_EQ(info.icon0_size, 16);

    /* Scenario 2: Homebrew with custom DISC_ID (not starting with UC, UL, NP) */
    pbp_sz = build_synthetic_pbp(pbp_buf, "MYGAME01", "My Awesome Homebrew", "MG");
    mock_vfs_write_file("host0:/EBOOT.PBP", pbp_buf, pbp_sz);
    ASSERT_EQ(game_detector_identify_from_pbp("host0:/EBOOT.PBP", &info), GDIARY_OK);
    ASSERT_STR_EQ(info.game_id, "MYGAME01");
    ASSERT_STR_EQ(info.game_title, "My Awesome Homebrew");

    /* Scenario 3: Homebrew without DISC_ID (e.g. Cave Story) */
    pbp_sz = build_synthetic_pbp(pbp_buf, "", "Cave Story", "MG");
    mock_vfs_write_file("EBOOT.PBP", pbp_buf, pbp_sz);
    ASSERT_EQ(game_detector_identify_from_pbp("EBOOT.PBP", &info), GDIARY_OK);
    /* DJB2 of "cavestory" produces HBXF2817505 */
    ASSERT_STR_EQ(info.game_id, "HBXF2817505");
    ASSERT_STR_EQ(info.game_title, "Cave Story");

    /* Scenario 4: Truncated / Corrupt PBP */
    mock_vfs_write_file("corrupt.pbp", "not_a_pbp", 9);
    ASSERT_EQ(game_detector_identify_from_pbp("corrupt.pbp", &info), GDIARY_ERR_CORRUPT);

    /* Scenario 5: File not found */
    ASSERT_EQ(game_detector_identify_from_pbp("nonexistent.pbp", &info), GDIARY_ERR_NOT_FOUND);
}

TEST_CASE(test_game_detector_probe_virtual_mounts) {
    mock_vfs_reset();

    DetectedGameInfo info;
    u8 pbp_buf[4096];
    size_t pbp_sz = build_synthetic_pbp(pbp_buf, "UCJS10041", "Prince of Persia", "MG");

    /* Test 1: Probe finds umd0:/EBOOT.PBP (PPSSPP 1.20.4 external mount) */
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, pbp_sz);
    ASSERT_EQ(game_detector_probe_active_pbp(&info), GDIARY_OK);
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
    ASSERT_STR_EQ(info.found_pbp_path, "umd0:/EBOOT.PBP");

    /* Test 2: Probe finds host0:/EBOOT.PBP (PPSSPP upstream external mount) */
    mock_vfs_reset();
    mock_vfs_write_file("host0:/EBOOT.PBP", pbp_buf, pbp_sz);
    ASSERT_EQ(game_detector_probe_active_pbp(&info), GDIARY_OK);
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
    ASSERT_STR_EQ(info.found_pbp_path, "host0:/EBOOT.PBP");

    /* Test 3: Probe finds EBOOT.PBP in cwd */
    mock_vfs_reset();
    mock_vfs_write_file("EBOOT.PBP", pbp_buf, pbp_sz);
    ASSERT_EQ(game_detector_probe_active_pbp(&info), GDIARY_OK);
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
    ASSERT_STR_EQ(info.found_pbp_path, "EBOOT.PBP");

    /* Test 4: Probe non-standard name via directory enumeration (e.g. prince.pbp) */
    mock_vfs_reset();
    mock_vfs_write_file("umd0:/prince.pbp", pbp_buf, pbp_sz);
    ASSERT_EQ(game_detector_probe_active_pbp(&info), GDIARY_OK);
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
    ASSERT_STR_EQ(info.found_pbp_path, "umd0:/prince.pbp");

    /* Test 5: Fallback from game_detector_identify_from_file when disc0 doesn't exist */
    mock_vfs_reset();
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, pbp_sz);
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
}

void run_game_detector_tests(void) {
    RUN_TEST(test_game_detector_normalize_and_uid);
    RUN_TEST(test_game_detector_parse_memory);
    RUN_TEST(test_game_detector_identify_from_file);
    RUN_TEST(test_game_detector_pbp_and_homebrew_parity);
    RUN_TEST(test_game_detector_probe_virtual_mounts);
}
