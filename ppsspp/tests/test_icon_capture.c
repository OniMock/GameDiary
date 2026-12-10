#include "test_harness.h"
#include "mock_pspkernel.h"
#include "icon_capture.h"
#include "common/models.h"
#include <string.h>

static const u8 DUMMY_PNG[16] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
    0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52
};

TEST_CASE(test_icon_capture_from_disc0) {
    mock_vfs_reset();

    /* Stage disc0:/PSP_GAME/ICON0.PNG */
    mock_vfs_write_file("disc0:/PSP_GAME/ICON0.PNG", DUMMY_PNG, sizeof(DUMMY_PNG));

    const char *icons_dir = "ms0:/PSP/COMMON/GameDiary/icons";
    int res = ppsspp_capture_icon("ULUS-10160", CAT_PSP, icons_dir, "disc0:/PSP_GAME/SYSDIR/BOOT.BIN");
    ASSERT_EQ(res, 0);

    /* Verify captured icon at ms0:/PSP/COMMON/GameDiary/icons/ULUS10160.png */
    char dest_path[256];
    snprintf(dest_path, sizeof(dest_path), "%s/ULUS10160.png", icons_dir);
    ASSERT_TRUE(mock_vfs_file_exists(dest_path));
    ASSERT_EQ((size_t)mock_vfs_get_file_size(dest_path), sizeof(DUMMY_PNG));

    /* Verify idempotent call: if valid PNG exists, skips re-extraction */
    int res2 = ppsspp_capture_icon("ULUS-10160", CAT_PSP, icons_dir, "disc0:/PSP_GAME/SYSDIR/BOOT.BIN");
    ASSERT_EQ(res2, 0);
}

TEST_CASE(test_icon_capture_missing_and_corrupt) {
    mock_vfs_reset();
    const char *icons_dir = "ms0:/PSP/COMMON/GameDiary/icons";

    /* Missing icon: returns negative gracefully without crashing */
    int res = ppsspp_capture_icon("ULUS-99999", CAT_PSP, icons_dir, "disc0:/PSP_GAME/SYSDIR/BOOT.BIN");
    ASSERT_TRUE(res < 0);

    /* Corrupt icon staged on disc0 (not a valid PNG) */
    mock_vfs_write_file("disc0:/PSP_GAME/ICON0.PNG", "NOT_A_PNG", 9);
    int res2 = ppsspp_capture_icon("ULUS-99998", CAT_PSP, icons_dir, "disc0:/PSP_GAME/SYSDIR/BOOT.BIN");
    ASSERT_TRUE(res2 < 0);

    char bad_dest[256];
    snprintf(bad_dest, sizeof(bad_dest), "%s/ULUS99998.png", icons_dir);
    /* Should NOT leave corrupt file behind */
    ASSERT_FALSE(mock_vfs_file_exists(bad_dest));
}

TEST_CASE(test_icon_capture_invalid_args_and_sidecars) {
    mock_vfs_reset();
    const char *icons_dir = "ms0:/PSP/COMMON/GameDiary/icons";

    /* Invalid args */
    ASSERT_EQ(ppsspp_capture_icon(NULL, CAT_PSP, icons_dir, "disc0:/PSP_GAME/SYSDIR/BOOT.BIN"), -1);
    ASSERT_EQ(ppsspp_capture_icon("", CAT_PSP, icons_dir, "disc0:/PSP_GAME/SYSDIR/BOOT.BIN"), -1);
    ASSERT_EQ(ppsspp_capture_icon("ULUS10160", CAT_PSP, NULL, "disc0:/PSP_GAME/SYSDIR/BOOT.BIN"), -1);

    /* Sidecar ICON0.PNG for homebrew (CAT_HOMEBREW) */
    mock_vfs_write_file("ms0:/PSP/GAME/HB1/EBOOT.PBP", "NOTPBP", 6);
    mock_vfs_write_file("ms0:/PSP/GAME/HB1/ICON0.PNG", DUMMY_PNG, sizeof(DUMMY_PNG));
    ASSERT_EQ(ppsspp_capture_icon("HB00001", CAT_HOMEBREW, icons_dir, "ms0:/PSP/GAME/HB1/EBOOT.PBP"), 0);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/icons/HB00001.png"));

    /* Lowercase sidecar icon0.png when ICON0.PNG is missing */
    mock_vfs_write_file("ms0:/PSP/GAME/HB2/EBOOT.PBP", "NOTPBP", 6);
    mock_vfs_write_file("ms0:/PSP/GAME/HB2/icon0.png", DUMMY_PNG, sizeof(DUMMY_PNG));
    ASSERT_EQ(ppsspp_capture_icon("HB00002", CAT_HOMEBREW, icons_dir, "ms0:/PSP/GAME/HB2/EBOOT.PBP"), 0);
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/icons/HB00002.png"));

    /* Truncated (<8 bytes) existing icon is rejected and replaced by valid PBP embedded ICON0 */
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/icons/HB00003.png", "TINY", 4);
    /* Build minimal PBP header (40 bytes) with ICON0 at offset 40, size 16 */
    u8 pbp[56];
    memset(pbp, 0, sizeof(pbp));
    pbp[0] = 0x00; pbp[1] = 'P'; pbp[2] = 'B'; pbp[3] = 'P';
    /* offset[0]=param.sfo=40, offset[1]=icon0=40, offset[2]=icon1=56 */
    pbp[8]  = 40;
    pbp[12] = 40;
    pbp[16] = 56;
    pbp[20] = 56; pbp[24] = 56; pbp[28] = 56; pbp[32] = 56; pbp[36] = 56;
    memcpy(pbp + 40, DUMMY_PNG, sizeof(DUMMY_PNG));
    mock_vfs_write_file("ms0:/PSP/GAME/HB3/EBOOT.PBP", pbp, sizeof(pbp));
    ASSERT_EQ(ppsspp_capture_icon("HB00003", CAT_HOMEBREW, icons_dir, "ms0:/PSP/GAME/HB3/EBOOT.PBP"), 0);
    ASSERT_EQ((size_t)mock_vfs_get_file_size("ms0:/PSP/COMMON/GameDiary/icons/HB00003.png"), sizeof(DUMMY_PNG));
}

void run_icon_capture_tests(void) {
    RUN_TEST(test_icon_capture_from_disc0);
    RUN_TEST(test_icon_capture_missing_and_corrupt);
    RUN_TEST(test_icon_capture_invalid_args_and_sidecars);
}
