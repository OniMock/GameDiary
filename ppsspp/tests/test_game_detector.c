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

    u32 k0_len = (u32)strlen(k0) + 1;
    u32 k1_len = (u32)strlen(k1) + 1;
    u32 k2_len = (u32)strlen(k2) + 1;

    u32 keys_total = k0_len + k1_len + k2_len;
    u32 data_ofs = key_ofs + keys_total;
    while (data_ofs % 4 != 0) data_ofs++;

    put_le32(&out_buf[12], data_ofs);

    /* Copy keys */
    memcpy(&out_buf[key_ofs], k0, k0_len);
    memcpy(&out_buf[key_ofs + k0_len], k1, k1_len);
    memcpy(&out_buf[key_ofs + k0_len + k1_len], k2, k2_len);

    /* Data */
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

    /* Entry 0: DISC_ID */
    u32 e0 = header_size;
    put_le16(&out_buf[e0], 0);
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

static size_t build_synthetic_pbp_full(u8 *out_buf,
                                       const char *disc_id,
                                       const char *title,
                                       const char *category,
                                       const char *mod_name,
                                       const u8 *custom_elf,
                                       size_t custom_elf_sz,
                                       int has_valid_icon0) {
    u8 sfo_buf[1024];
    size_t sfo_sz = build_synthetic_sfo(sfo_buf, disc_id ? disc_id : "", title ? title : "", category ? category : "MG");

    memset(out_buf, 0, 8192);
    /* Magic "\0PBP" */
    out_buf[0] = 0x00;
    out_buf[1] = 'P';
    out_buf[2] = 'B';
    out_buf[3] = 'P';
    /* Version 1.0 */
    put_le32(&out_buf[4], 0x00010000);

    u32 sfo_ofs = 40;
    u32 icon0_ofs = sfo_ofs + (u32)sfo_sz;
    while (icon0_ofs % 4 != 0) icon0_ofs++;

    u32 icon0_len = 0;
    if (has_valid_icon0) {
        /* 16-byte fake PNG */
        u8 png_sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
        memcpy(&out_buf[icon0_ofs], png_sig, 8);
        icon0_len = 16;
    }

    u32 icon1_ofs = icon0_ofs + icon0_len;
    while (icon1_ofs % 4 != 0) icon1_ofs++;
    u32 pic0_ofs = icon1_ofs;
    u32 pic1_ofs = icon1_ofs;
    u32 snd0_ofs = icon1_ofs;
    u32 elf_ofs = icon1_ofs;

    u32 elf_len = 0;
    if (custom_elf && custom_elf_sz > 0) {
        memcpy(&out_buf[elf_ofs], custom_elf, custom_elf_sz);
        elf_len = (u32)custom_elf_sz;
    } else {
        out_buf[elf_ofs + 0] = 0x7f;
        out_buf[elf_ofs + 1] = 'E';
        out_buf[elf_ofs + 2] = 'L';
        out_buf[elf_ofs + 3] = 'F';
        elf_len = 64;
        if (mod_name && mod_name[0] != '\0') {
            strncpy((char*)&out_buf[elf_ofs + 16], mod_name, 31);
        }
    }
    while (elf_len % 4 != 0) elf_len++;

    u32 psar_ofs = elf_ofs + elf_len;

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

static size_t build_synthetic_pbp(u8 *out_buf, const char *disc_id, const char *title, const char *category) {
    return build_synthetic_pbp_full(out_buf, disc_id, title, category, NULL, NULL, 0, 1);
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

TEST_CASE(test_game_detector_pbp_and_homebrew_parity) {
    mock_vfs_reset();

    /* Scenario 1: SDLPoP-PSP (TITLE="Prince of Persia", DISC_ID="UCJS10041", CATEGORY="MG") */
    u8 pbp_buf[8192];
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
    u8 pbp_buf[8192];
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

/* -------------------------------------------------------------
 *  11 Mandatory Test Scenarios
 * -------------------------------------------------------------
 */

/* Scenario 1: SDLPoP-PSP com UCJS10041 spoofing */
TEST_CASE(test_game_detector_scenario_1_sdlpop_ucjs10041) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "SDL App", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 2400000;
    mock_set_active_modules(&mod, 1);

    u8 pbp_buf[8192];
    size_t sz = build_synthetic_pbp_full(pbp_buf, "UCJS10041", "Prince of Persia", "MG", "SDL App", NULL, 0, 1);
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, sz);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_EQ(info.is_homebrew, 1);
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
    ASSERT_STR_EQ(info.raw_game_id, "UCJS10041");
    ASSERT_STR_EQ(info.game_title, "Prince of Persia");
    ASSERT_STR_EQ(info.category, "MG");
    ASSERT_STR_EQ(info.active_module_name, "SDL App");
    ASSERT_EQ(info.active_module_text_size, 2400000);
    ASSERT_EQ(info.is_ambiguous, 0);
    ASSERT_TRUE(info.game_uid > 0);
}

/* Scenario 2: PBP inside ms0:/PSP/GAME/ */
TEST_CASE(test_game_detector_scenario_2_ms0_subfolder) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "SDL App", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 2400000;
    mock_set_active_modules(&mod, 1);

    u8 pbp_buf[8192];
    size_t sz = build_synthetic_pbp_full(pbp_buf, "UCJS10041", "Prince of Persia", "MG", "SDL App", NULL, 0, 1);
    mock_vfs_write_file("ms0:/PSP/GAME/SDLPoP-PSP/EBOOT.PBP", pbp_buf, sz);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_EQ(info.is_homebrew, 1);
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
    ASSERT_STR_EQ(info.found_pbp_path, "ms0:/PSP/GAME/SDLPoP-PSP/EBOOT.PBP");
}

/* Scenario 3: PBP outside ms0: on external mount umd0: */
TEST_CASE(test_game_detector_scenario_3_external_mount_umd0) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "SDL App", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 2400000;
    mock_set_active_modules(&mod, 1);

    u8 pbp_buf[8192];
    size_t sz = build_synthetic_pbp_full(pbp_buf, "UCJS10041", "Prince of Persia", "MG", "SDL App", NULL, 0, 1);
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, sz);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_EQ(info.is_homebrew, 1);
    ASSERT_STR_EQ(info.found_pbp_path, "umd0:/EBOOT.PBP");
}

/* Scenario 4: Non-standard PBP name (prince.pbp) */
TEST_CASE(test_game_detector_scenario_4_non_standard_pbp_name) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "SDL App", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 2400000;
    mock_set_active_modules(&mod, 1);

    u8 pbp_buf[8192];
    size_t sz = build_synthetic_pbp_full(pbp_buf, "UCJS10041", "Prince of Persia", "MG", "SDL App", NULL, 0, 1);
    mock_vfs_write_file("umd0:/prince.pbp", pbp_buf, sz);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_EQ(info.is_homebrew, 1);
    ASSERT_STR_EQ(info.found_pbp_path, "umd0:/prince.pbp");
    ASSERT_STR_EQ(info.game_id, "HBX608CBD9F");
}

/* Scenario 5: Multiple PBPs in directory, correlated via active module */
TEST_CASE(test_game_detector_scenario_5_multiple_pbps_module_correlation) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "TargetMod", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 1500000;
    mock_set_active_modules(&mod, 1);

    u8 pbp1[8192];
    size_t sz1 = build_synthetic_pbp_full(pbp1, "HB1", "Wrong Game", "MG", "OtherMod", NULL, 0, 1);
    mock_vfs_write_file("umd0:/game1.pbp", pbp1, sz1);

    u8 pbp2[8192];
    size_t sz2 = build_synthetic_pbp_full(pbp2, "HB2", "Target Game", "MG", "TargetMod", NULL, 0, 1);
    mock_vfs_write_file("umd0:/game2.pbp", pbp2, sz2);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_STR_EQ(info.game_title, "Target Game");
    ASSERT_STR_EQ(info.found_pbp_path, "umd0:/game2.pbp");
    ASSERT_EQ(info.is_ambiguous, 0);
}

/* Scenario 6: Invalid or truncated PBP */
TEST_CASE(test_game_detector_scenario_6_invalid_or_truncated_pbp) {
    mock_vfs_reset();
    DetectedGameInfo info;

    /* 6a: Truncated header (< 40 bytes) */
    mock_vfs_write_file("umd0:/EBOOT.PBP", "\0PBP\x01\x00\x00\x00", 8);
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/EBOOT.PBP", &info), GDIARY_ERR_CORRUPT);

    /* 6b: Invalid magic */
    u8 bad_magic[64];
    memset(bad_magic, 0, sizeof(bad_magic));
    memcpy(bad_magic, "NOPE", 4);
    mock_vfs_write_file("umd0:/EBOOT.PBP", bad_magic, sizeof(bad_magic));
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/EBOOT.PBP", &info), GDIARY_ERR_CORRUPT);

    /* 6c: Inverted offsets (sfo_ofs > icon0_ofs) */
    u8 bad_offsets[128];
    memset(bad_offsets, 0, sizeof(bad_offsets));
    memcpy(bad_offsets, "\0PBP\x00\x00\x01\x00", 8);
    put_le32(&bad_offsets[8], 100);  /* sfo_ofs */
    put_le32(&bad_offsets[12], 50);  /* icon0_ofs < sfo_ofs */
    mock_vfs_write_file("umd0:/EBOOT.PBP", bad_offsets, sizeof(bad_offsets));
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/EBOOT.PBP", &info), GDIARY_ERR_CORRUPT);

    /* 6d: Offsets beyond file size */
    put_le32(&bad_offsets[12], 200);
    put_le32(&bad_offsets[16], 300);
    put_le32(&bad_offsets[20], 300);
    put_le32(&bad_offsets[24], 300);
    put_le32(&bad_offsets[28], 300);
    put_le32(&bad_offsets[32], 300);
    put_le32(&bad_offsets[36], 99999); /* psar_ofs beyond file */
    mock_vfs_write_file("umd0:/EBOOT.PBP", bad_offsets, sizeof(bad_offsets));
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/EBOOT.PBP", &info), GDIARY_ERR_CORRUPT);
}

/* Scenario 7: Invalid or missing DISC_ID in SFO */
TEST_CASE(test_game_detector_scenario_7_invalid_or_missing_disc_id_sfo) {
    mock_vfs_reset();
    DetectedGameInfo info;

    /* SFO with no DISC_ID (empty string) -> fallback to DJB2 of title */
    u8 pbp_buf[8192];
    size_t sz = build_synthetic_pbp_full(pbp_buf, "", "Cave Story", "MG", NULL, NULL, 0, 1);
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, sz);
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/EBOOT.PBP", &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_STR_EQ(info.game_id, "HBXF2817505");
    ASSERT_STR_EQ(info.game_title, "Cave Story");

    /* Corrupted SFO block inside PBP (magic corrupted) */
    u32 sfo_ofs = get_le32(&pbp_buf[8]);
    pbp_buf[sfo_ofs] = 0xFF;
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, sz);
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/EBOOT.PBP", &info), GDIARY_ERR_CORRUPT);
}

/* Scenario 8: Same module names with distinct binaries (ambiguity flag & deterministic fallback) */
TEST_CASE(test_game_detector_scenario_8_same_module_distinct_binaries_ambiguity) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "SameMod", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 500000;
    mock_set_active_modules(&mod, 1);

    /* Two distinct binaries with same module name */
    u8 elf1[128];
    memset(elf1, 0, sizeof(elf1));
    memcpy(elf1, "\x7f" "ELF", 4);
    strncpy((char*)&elf1[16], "SameMod", 31);
    elf1[40] = 0xAA;

    u8 elf2[128];
    memset(elf2, 0, sizeof(elf2));
    memcpy(elf2, "\x7f" "ELF", 4);
    strncpy((char*)&elf2[16], "SameMod", 31);
    elf2[40] = 0xBB; /* Different byte -> different CRC32 */

    u8 pbp1[8192], pbp2[8192];
    size_t sz1 = build_synthetic_pbp_full(pbp1, "HB1", "Game Alpha", "MG", NULL, elf1, sizeof(elf1), 1);
    size_t sz2 = build_synthetic_pbp_full(pbp2, "HB2", "Game Beta", "MG", NULL, elf2, sizeof(elf2), 1);

    mock_vfs_write_file("umd0:/alpha.pbp", pbp1, sz1);
    mock_vfs_write_file("umd0:/beta.pbp", pbp2, sz2);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_ambiguous, 1);
    ASSERT_EQ(info.is_identified, 0);
    ASSERT_STR_EQ(info.found_pbp_path, "");
    ASSERT_STR_EQ(info.game_title, "");
}

/* Scenario 9: Identical binaries under different file names */
TEST_CASE(test_game_detector_scenario_9_identical_binaries_different_names) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "IdenticalMod", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 500000;
    mock_set_active_modules(&mod, 1);

    u8 pbp[8192];
    size_t sz = build_synthetic_pbp_full(pbp, "HB1", "Identical Game", "MG", "IdenticalMod", NULL, 0, 1);

    /* Write identical binary to backup.pbp and EBOOT.PBP */
    mock_vfs_write_file("umd0:/backup.pbp", pbp, sz);
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp, sz);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_EQ(info.is_ambiguous, 0); /* Same binary -> NOT ambiguous */
    ASSERT_STR_EQ(info.found_pbp_path, "umd0:/EBOOT.PBP"); /* Conventionally prefers EBOOT.PBP */
}

/* Scenario 10: Commercial ISO/CSO regression (disc0 PARAM.SFO has priority over PBP) */
TEST_CASE(test_game_detector_scenario_10_iso_cso_commercial_regression) {
    mock_vfs_reset();

    /* Put both commercial disc0 PARAM.SFO AND umd0:/EBOOT.PBP */
    u8 sfo_buf[1024];
    size_t sfo_sz = build_synthetic_sfo(sfo_buf, "ULUS-10160", "Grand Theft Auto", "UG");
    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", sfo_buf, sfo_sz);

    u8 pbp_buf[8192];
    size_t pbp_sz = build_synthetic_pbp_full(pbp_buf, "UCJS10041", "Prince of Persia", "MG", "SDL App", NULL, 0, 1);
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, pbp_sz);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_EQ(info.is_homebrew, 0); /* Commercial ISO/CSO, not homebrew! */
    ASSERT_STR_EQ(info.game_id, "ULUS10160");
    ASSERT_STR_EQ(info.game_title, "Grand Theft Auto");
    ASSERT_STR_EQ(info.category, "UG");
}

/* Scenario 11: ICON0.PNG extraction and signature validation */
TEST_CASE(test_game_detector_scenario_11_icon0_png_validation) {
    mock_vfs_reset();
    DetectedGameInfo info;

    /* PBP with valid 16-byte PNG */
    u8 pbp_buf[8192];
    size_t sz = build_synthetic_pbp_full(pbp_buf, "HB1", "Icon Game", "MG", NULL, NULL, 0, 1);
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp_buf, sz);
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/EBOOT.PBP", &info), GDIARY_OK);
    ASSERT_EQ(info.icon0_size, 16);
    ASSERT_TRUE(info.icon0_offset > 0);

    /* Verify PNG signature in file at icon0_offset */
    u8 read_sig[8];
    SceUID fd = sceIoOpen("umd0:/EBOOT.PBP", PSP_O_RDONLY, 0777);
    sceIoLseek(fd, info.icon0_offset, PSP_SEEK_SET);
    sceIoRead(fd, read_sig, 8);
    sceIoClose(fd);
    u8 exp_sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    ASSERT_EQ(memcmp(read_sig, exp_sig, 8), 0);

    /* PBP with no icon (has_valid_icon0 = 0) */
    sz = build_synthetic_pbp_full(pbp_buf, "HB1", "No Icon Game", "MG", NULL, NULL, 0, 0);
    mock_vfs_write_file("umd0:/NOICON.PBP", pbp_buf, sz);
    ASSERT_EQ(game_detector_identify_from_pbp("umd0:/NOICON.PBP", &info), GDIARY_OK);
    ASSERT_EQ(info.icon0_size, 0);
}

/* Scenario 12: Fallback to bare ELF without PBP container */
TEST_CASE(test_game_detector_scenario_12_bare_elf_fallback) {
    mock_vfs_reset();
    /* No files in VFS at all */
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "BareElfGame", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 100000;
    mock_set_active_modules(&mod, 1);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_EQ(info.is_homebrew, 1);
    ASSERT_STR_EQ(info.game_title, "BareElfGame");
    ASSERT_EQ(strncmp(info.game_id, "HBX", 3), 0);
    ASSERT_TRUE(info.game_uid > 0);
}

/* Scenario 13: Kernel module list self-exclusion of GameDiaryPPSSPP */
TEST_CASE(test_game_detector_scenario_13_kernel_module_self_exclusion) {
    mock_vfs_reset();
    SceKernelModuleInfo mods[4];
    memset(mods, 0, sizeof(mods));

    /* Module 0: GameDiaryPPSSPP (plugin self) */
    strncpy(mods[0].name, "GameDiaryPPSSPP", sizeof(mods[0].name) - 1);
    mods[0].text_size = 900000;

    /* Module 1: sceKernelLibrary (system) */
    strncpy(mods[1].name, "sceKernelLibrary", sizeof(mods[1].name) - 1);
    mods[1].text_size = 800000;

    /* Module 2: Actual Game */
    strncpy(mods[2].name, "ActualGame", sizeof(mods[2].name) - 1);
    mods[2].text_size = 500000;

    /* Module 3: Small helper module */
    strncpy(mods[3].name, "SmallHelper", sizeof(mods[3].name) - 1);
    mods[3].text_size = 10000;

    mock_set_active_modules(mods, 4);

    char active_mod[32];
    u32 text_addr = 0, text_size = 0;
    ASSERT_EQ(game_detector_get_active_module(active_mod, sizeof(active_mod), &text_addr, &text_size), GDIARY_OK);
    ASSERT_STR_EQ(active_mod, "ActualGame");
    ASSERT_EQ(text_size, 500000);
}

/* Scenario 14: Same binary DATA.PSP but distinct PARAM.SFO titles/IDs must NOT unify (ambiguity) */
TEST_CASE(test_game_detector_scenario_14_same_binary_distinct_sfo_ambiguity) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "SharedMod", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 500000;
    mock_set_active_modules(&mod, 1);

    u8 elf_shared[128];
    memset(elf_shared, 0, sizeof(elf_shared));
    memcpy(elf_shared, "\x7f" "ELF", 4);
    strncpy((char*)&elf_shared[16], "SharedMod", 31);
    elf_shared[40] = 0x55;

    u8 pbp1[8192], pbp2[8192];
    /* Exactly identical ELF, but DIFFERENT SFO title & ID */
    size_t sz1 = build_synthetic_pbp_full(pbp1, "HB1", "Game Alpha Edition", "MG", NULL, elf_shared, sizeof(elf_shared), 1);
    size_t sz2 = build_synthetic_pbp_full(pbp2, "HB2", "Game Beta Edition", "MG", NULL, elf_shared, sizeof(elf_shared), 1);

    mock_vfs_write_file("umd0:/alpha.pbp", pbp1, sz1);
    mock_vfs_write_file("umd0:/beta.pbp", pbp2, sz2);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    /* Despite identical binary code, different SFO metadata must trigger ambiguity! */
    ASSERT_EQ(info.is_ambiguous, 1);
    ASSERT_EQ(info.is_identified, 0);
    ASSERT_STR_EQ(info.found_pbp_path, "");
}

/* Scenario 15: Identical binary across umd0 and ms0 prefers canonical ms0 path */
TEST_CASE(test_game_detector_scenario_15_identical_binaries_prefers_ms0_path) {
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "SonicMod", sizeof(mod.name) - 1);
    mod.text_addr = 0x08900000;
    mod.text_size = 500000;
    mock_set_active_modules(&mod, 1);

    u8 pbp[8192];
    size_t sz = build_synthetic_pbp_full(pbp, "SONIC1", "Sonic The Hedgehog", "MG", "SonicMod", NULL, 0, 1);

    /* Write identical binary to umd0:/EBOOT.PBP AND ms0:/PSP/GAME/Sonic/EBOOT.PBP */
    mock_vfs_write_file("umd0:/EBOOT.PBP", pbp, sz);
    mock_vfs_write_file("ms0:/PSP/GAME/Sonic/EBOOT.PBP", pbp, sz);

    DetectedGameInfo info;
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_EQ(info.is_ambiguous, 0); /* Perfectly identical game -> not ambiguous */
    ASSERT_STR_EQ(info.found_pbp_path, "ms0:/PSP/GAME/Sonic/EBOOT.PBP"); /* Prefers ms0: canonical path! */
    ASSERT_STR_EQ(info.game_title, "Sonic The Hedgehog");
}

TEST_CASE(test_game_detector_corrupt_pbp_sfo_and_elf_fallback) {
    mock_vfs_reset();
    mock_reset_active_modules();

    /* 1. Corrupt PBP offsets (offset[0] beyond file size) */
    u8 bad_pbp[40];
    memset(bad_pbp, 0, sizeof(bad_pbp));
    bad_pbp[0] = 0x00; bad_pbp[1] = 'P'; bad_pbp[2] = 'B'; bad_pbp[3] = 'P';
    put_le32(&bad_pbp[8], 9999); /* param.sfo offset > file size */
    put_le32(&bad_pbp[12], 10000);
    mock_vfs_write_file("ms0:/PSP/GAME/BADPBP/EBOOT.PBP", bad_pbp, sizeof(bad_pbp));
    DetectedGameInfo info;
    ASSERT_TRUE(game_detector_identify_from_file("ms0:/PSP/GAME/BADPBP/EBOOT.PBP", &info) != GDIARY_OK);

    /* 2. Valid PBP wrapper with corrupt SFO magic */
    u8 bad_sfo_pbp[80];
    memset(bad_sfo_pbp, 0, sizeof(bad_sfo_pbp));
    bad_sfo_pbp[0] = 0x00; bad_sfo_pbp[1] = 'P'; bad_sfo_pbp[2] = 'B'; bad_sfo_pbp[3] = 'P';
    put_le32(&bad_sfo_pbp[8], 40);
    put_le32(&bad_sfo_pbp[12], 80);
    memcpy(&bad_sfo_pbp[40], "NOPE", 4);
    mock_vfs_write_file("ms0:/PSP/GAME/BADSFO/EBOOT.PBP", bad_sfo_pbp, sizeof(bad_sfo_pbp));
    ASSERT_TRUE(game_detector_identify_from_file("ms0:/PSP/GAME/BADSFO/EBOOT.PBP", &info) != GDIARY_OK);

    /* 3. PBP with valid PARAM.SFO and DATA.PSP > 16384 bytes so 64B overlap seek triggers */
    static u8 big_pbp[20000];
    memset(big_pbp, 0, sizeof(big_pbp));
    size_t pbp_sz = build_synthetic_pbp_full(big_pbp, "ULUS10160", "Big ELF Game", "MG", "BigMod", NULL, 0, 1);
    /* Expand DATA.PSP region (offset[5] - offset[4]) beyond 16384 bytes and move module name past 16384 */
    u32 data_psp_ofs = (u32)(big_pbp[24] | (big_pbp[25] << 8) | (big_pbp[26] << 16) | (big_pbp[27] << 24));
    (void)pbp_sz;
    put_le32(&big_pbp[28], sizeof(big_pbp)); /* data.psar = end of file */
    if (data_psp_ofs + 17000 < sizeof(big_pbp)) {
        memset(&big_pbp[data_psp_ofs], 0, sizeof(big_pbp) - data_psp_ofs);
        memcpy(&big_pbp[data_psp_ofs], "\x7f" "ELF", 4);
        memcpy(&big_pbp[data_psp_ofs + 17000], "BigMod", 7);
    }
    SceKernelModuleInfo big_mod;
    memset(&big_mod, 0, sizeof(big_mod));
    strncpy(big_mod.name, "BigMod", sizeof(big_mod.name) - 1);
    big_mod.text_size = 500000;
    mock_set_active_modules(&big_mod, 1);
    mock_vfs_write_file("ms0:/PSP/GAME/ELFONLY/EBOOT.PBP", big_pbp, sizeof(big_pbp));
    ASSERT_EQ(game_detector_identify_from_file(NULL, &info), GDIARY_OK);
    ASSERT_EQ(info.is_identified, 1);
    ASSERT_STR_EQ(info.game_title, "Big ELF Game");
    mock_reset_active_modules();
}

TEST_CASE(test_game_detector_fingerprint_cache_paths) {
    mock_vfs_reset();
    mock_reset_active_modules();

    /* 1. disc0 PARAM.SFO fingerprint cache hit */
    u8 sfo[512];
    memset(sfo, 0, sizeof(sfo));
    sfo[0] = 0x00; sfo[1] = 'P'; sfo[2] = 'S'; sfo[3] = 'F';
    put_le32(&sfo[4], 0x00000101);
    put_le32(&sfo[8], 52);
    put_le32(&sfo[12], 80);
    put_le32(&sfo[16], 2);
    memcpy(&sfo[52], "DISC_ID\0TITLE\0", 14);
    memcpy(&sfo[80], "ULUS10160\0", 10);
    memcpy(&sfo[96], "Test Disc\0", 10);
    put_le16(&sfo[20], 0); put_le16(&sfo[22], 0x0204); put_le32(&sfo[24], 10); put_le32(&sfo[28], 16); put_le32(&sfo[32], 0);
    put_le16(&sfo[36], 8); put_le16(&sfo[38], 0x0204); put_le32(&sfo[40], 10); put_le32(&sfo[44], 64); put_le32(&sfo[48], 16);
    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", sfo, 150);

    GameProbeFingerprint fp;
    memset(&fp, 0, sizeof(fp));
    DetectedGameInfo cur, next;
    memset(&cur, 0, sizeof(cur));
    memset(&next, 0, sizeof(next));
    cur.is_identified = 1; /* Start with identified=1 and fp.initialized=0 to hit L686-689 on 2nd call */
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), 1);
    cur = next;
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), 0);
    ASSERT_EQ(fp.initialized, 1);

    /* 2. PBP module fingerprint cache hit */
    mock_vfs_reset();
    SceKernelModuleInfo mod;
    memset(&mod, 0, sizeof(mod));
    strncpy(mod.name, "CacheMod", sizeof(mod.name) - 1);
    mod.text_addr = 0x08804000;
    mod.text_size = 500000;
    mock_set_active_modules(&mod, 1);

    u8 pbp[8192];
    size_t sz = build_synthetic_pbp_full(pbp, "CACHE1", "Cache Game", "MG", "CacheMod", NULL, 0, 1);
    mock_vfs_write_file("ms0:/PSP/GAME/Cache/EBOOT.PBP", pbp, sz);

    memset(&fp, 0, sizeof(fp));
    memset(&cur, 0, sizeof(cur));
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), 1);
    cur = next;
    game_detector_poll_runtime_change(&cur, &fp, &next);
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), 0);
    mock_reset_active_modules();

    /* 2b. No active module -> L279 & L715, plus 2 distinct PBPs -> L537-538 */
    u8 pbp2[8192];
    size_t sz2 = build_synthetic_pbp_full(pbp2, "CACHE2", "Other Cache Game", "MG", "OtherMod", NULL, 0, 1);
    mock_vfs_write_file("ms0:/PSP/GAME/Cache2/EBOOT.PBP", pbp2, sz2);
    ASSERT_EQ(game_detector_identify_from_file(NULL, &cur), GDIARY_OK);
    ASSERT_EQ(cur.is_ambiguous, 1);

    /* 2c. Corrupt SFO key_ofs/data_ofs/count -> L186-201 */
    u8 bad_sfo[128];
    memset(bad_sfo, 0, sizeof(bad_sfo));
    bad_sfo[0] = 0x00; bad_sfo[1] = 'P'; bad_sfo[2] = 'S'; bad_sfo[3] = 'F';
    put_le32(&bad_sfo[4], 0x00000101);
    put_le32(&bad_sfo[8], 9999); /* key_ofs > size */
    put_le32(&bad_sfo[12], 80);
    put_le32(&bad_sfo[16], 1);
    game_detector_identify_from_memory(bad_sfo, sizeof(bad_sfo), &cur);
    ASSERT_EQ(cur.is_identified, 0);

    put_le32(&bad_sfo[8], 40);
    put_le32(&bad_sfo[16], 500); /* count too large */
    game_detector_identify_from_memory(bad_sfo, sizeof(bad_sfo), &cur);
    ASSERT_EQ(cur.is_identified, 0);

    /* 3. Direct PBP correlation error paths (L291-319) */
    u32 crc_out = 0;
    mock_vfs_write_file("ms0:/tiny.pbp", "TINY", 4);
    ASSERT_EQ(game_detector_check_pbp_correlation("ms0:/tiny.pbp", "Mod", &crc_out), GDIARY_ERR_CORRUPT);

    u8 bad_magic[40];
    memset(bad_magic, 0, sizeof(bad_magic));
    mock_vfs_write_file("ms0:/badmagic.pbp", bad_magic, sizeof(bad_magic));
    ASSERT_EQ(game_detector_check_pbp_correlation("ms0:/badmagic.pbp", "Mod", &crc_out), GDIARY_ERR_CORRUPT);

    u8 bad_ofs[40];
    memset(bad_ofs, 0, sizeof(bad_ofs));
    bad_ofs[0] = 0x00; bad_ofs[1] = 'P'; bad_ofs[2] = 'B'; bad_ofs[3] = 'P';
    put_le32(&bad_ofs[32], 10); /* elf_ofs < 40 */
    put_le32(&bad_ofs[36], 20);
    mock_vfs_write_file("ms0:/badofs.pbp", bad_ofs, sizeof(bad_ofs));
    ASSERT_EQ(game_detector_check_pbp_correlation("ms0:/badofs.pbp", "Mod", &crc_out), GDIARY_ERR_CORRUPT);

    put_le32(&bad_ofs[32], 40);
    put_le32(&bad_ofs[36], 200);
    mock_vfs_write_file("ms0:/eof_elf.pbp", bad_ofs, sizeof(bad_ofs));
    ASSERT_EQ(game_detector_check_pbp_correlation("ms0:/eof_elf.pbp", "Mod", &crc_out), GDIARY_ERR_CORRUPT);

    /* 4. PBP with sfo_len < 20 (L186-187), get_active_module not found (L279),
     *    self-exclusion in probe_active_pbp (L434), poll_runtime_change ambiguous (L715) */
    u8 tiny_sfo_pbp[64];
    memset(tiny_sfo_pbp, 0, sizeof(tiny_sfo_pbp));
    tiny_sfo_pbp[0] = 0x00; tiny_sfo_pbp[1] = 'P'; tiny_sfo_pbp[2] = 'B'; tiny_sfo_pbp[3] = 'P';
    put_le32(&tiny_sfo_pbp[8], 40);
    put_le32(&tiny_sfo_pbp[12], 50); /* sfo_len = 10 < 20 */
    put_le32(&tiny_sfo_pbp[16], 50);
    put_le32(&tiny_sfo_pbp[20], 50);
    put_le32(&tiny_sfo_pbp[24], 50);
    put_le32(&tiny_sfo_pbp[28], 50);
    put_le32(&tiny_sfo_pbp[32], 50);
    put_le32(&tiny_sfo_pbp[36], 64);
    mock_vfs_write_file("ms0:/tinysfo.pbp", tiny_sfo_pbp, sizeof(tiny_sfo_pbp));
    ASSERT_EQ(game_detector_identify_from_file("ms0:/tinysfo.pbp", &cur), GDIARY_ERR_CORRUPT);

    /* Only sceKernelLibrary loaded -> L279 */
    SceKernelModuleInfo sys_mod;
    memset(&sys_mod, 0, sizeof(sys_mod));
    strncpy(sys_mod.name, "sceKernelLibrary", sizeof(sys_mod.name) - 1);
    sys_mod.text_size = 10000;
    mock_set_active_modules(&sys_mod, 1);
    char tmp_name[32];
    ASSERT_EQ(game_detector_get_active_module(tmp_name, sizeof(tmp_name), NULL, NULL), GDIARY_ERR_NOT_FOUND);

    /* Self-exclusion GameDiaryPPSSPP -> L434 / L279 */
    strncpy(sys_mod.name, "GameDiaryPPSSPP", sizeof(sys_mod.name) - 1);
    mock_set_active_modules(&sys_mod, 1);
    game_detector_probe_active_pbp(&cur);

    /* poll_runtime_change with ambiguous PBPs -> L715 */
    mock_vfs_reset();
    strncpy(sys_mod.name, "SharedMod", sizeof(sys_mod.name) - 1);
    sys_mod.text_size = 500000;
    mock_set_active_modules(&sys_mod, 1);
    mock_vfs_write_file("ms0:/PSP/GAME/Amb1/EBOOT.PBP", pbp, sz);
    mock_vfs_write_file("ms0:/PSP/GAME/Amb2/EBOOT.PBP", pbp2, sz2);
    memset(&fp, 0, sizeof(fp));
    memset(&cur, 0, sizeof(cur));
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), GDIARY_ERR_NOT_FOUND);
    mock_reset_active_modules();

    /* 5. poll_runtime_change: disc0 SFO changed CRC but same game_id (L686-689),
     *    < 20B SFO (L660), corrupt SFO (L671) */
    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", sfo, 150);
    memset(&fp, 0, sizeof(fp));
    memset(&cur, 0, sizeof(cur));
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), 1);
    cur = next;
    /* fp is still uninitialized until caller or 2nd poll; initialize via 2nd poll then alter TITLE byte */
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), 0);
    sfo[97] = 'X';
    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", sfo, 150);
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), 0);

    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", "SHORT", 5);
    ASSERT_EQ(game_detector_poll_runtime_change(&cur, &fp, &next), GDIARY_ERR_CORRUPT);

    u8 bad_psf[32];
    memset(bad_psf, 0, sizeof(bad_psf));
    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", bad_psf, sizeof(bad_psf));
    ASSERT_TRUE(game_detector_poll_runtime_change(&cur, &fp, &next) != 1);
}

void run_game_detector_tests(void) {
    RUN_TEST(test_game_detector_normalize_and_uid);
    RUN_TEST(test_game_detector_parse_memory);
    RUN_TEST(test_game_detector_identify_from_file);
    RUN_TEST(test_game_detector_pbp_and_homebrew_parity);
    RUN_TEST(test_game_detector_probe_virtual_mounts);
    RUN_TEST(test_game_detector_scenario_1_sdlpop_ucjs10041);
    RUN_TEST(test_game_detector_scenario_2_ms0_subfolder);
    RUN_TEST(test_game_detector_scenario_3_external_mount_umd0);
    RUN_TEST(test_game_detector_scenario_4_non_standard_pbp_name);
    RUN_TEST(test_game_detector_scenario_5_multiple_pbps_module_correlation);
    RUN_TEST(test_game_detector_scenario_6_invalid_or_truncated_pbp);
    RUN_TEST(test_game_detector_scenario_7_invalid_or_missing_disc_id_sfo);
    RUN_TEST(test_game_detector_scenario_8_same_module_distinct_binaries_ambiguity);
    RUN_TEST(test_game_detector_scenario_9_identical_binaries_different_names);
    RUN_TEST(test_game_detector_scenario_10_iso_cso_commercial_regression);
    RUN_TEST(test_game_detector_scenario_11_icon0_png_validation);
    RUN_TEST(test_game_detector_scenario_12_bare_elf_fallback);
    RUN_TEST(test_game_detector_scenario_13_kernel_module_self_exclusion);
    RUN_TEST(test_game_detector_scenario_14_same_binary_distinct_sfo_ambiguity);
    RUN_TEST(test_game_detector_scenario_15_identical_binaries_prefers_ms0_path);
    RUN_TEST(test_game_detector_corrupt_pbp_sfo_and_elf_fallback);
    RUN_TEST(test_game_detector_fingerprint_cache_paths);
}
