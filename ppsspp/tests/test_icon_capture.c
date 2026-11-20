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

void run_icon_capture_tests(void) {
    RUN_TEST(test_icon_capture_from_disc0);
    RUN_TEST(test_icon_capture_missing_and_corrupt);
}
