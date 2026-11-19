/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Clock Provider Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "clock_provider.h"
#include "mock_pspkernel.h"

static int mock_custom_wall(const char *anchor, HostWallTime *out_time) {
    (void)anchor;
    out_time->year = 2026;
    out_time->month = 11;
    out_time->day = 18;
    out_time->hour = 22;
    out_time->minute = 0;
    out_time->second = 0;
    out_time->is_valid = 1;
    out_time->epoch_sec = 1795000000ULL;
    return GDIARY_OK;
}

static int mock_custom_emu(VirtualEmuTime *out_time) {
    out_time->emu_time_us = 99887766ULL;
    return GDIARY_OK;
}

TEST_CASE(test_clock_provider_init_and_mock_backend) {
    clock_provider_init("ms0:/custom_anchor.tmp");

    clock_provider_set_mock_backend(mock_custom_wall, mock_custom_emu);

    HostWallTime wall;
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_OK);
    ASSERT_EQ(wall.is_valid, 1);
    ASSERT_EQ(wall.hour, 22);

    VirtualEmuTime emu;
    ASSERT_EQ(clock_provider_get_emu_time(&emu), GDIARY_OK);
    ASSERT_EQ(emu.emu_time_us, 99887766ULL);

    clock_provider_reset_backend();
}

TEST_CASE(test_clock_provider_vfs_backend) {
    mock_vfs_reset();
    clock_provider_reset_backend();
    clock_provider_init("ms0:/PSP/SYSTEM/ppsspp_clock.tmp");

    /* Create anchor file with mtime 2026-11-18 21:45:30 */
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 21, 45, 30);
    mock_set_simulated_tick(1234567890ULL);

    HostWallTime wall;
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_OK);
    ASSERT_EQ(wall.is_valid, 1);
    ASSERT_EQ(wall.year, 2026);
    ASSERT_EQ(wall.minute, 45);
    ASSERT_EQ(wall.second, 30);
    ASSERT_TRUE(wall.epoch_sec > 0);

    VirtualEmuTime emu;
    ASSERT_EQ(clock_provider_get_emu_time(&emu), GDIARY_OK);
    ASSERT_EQ(emu.emu_time_us, 1234567890ULL);
}

TEST_CASE(test_clock_provider_errors) {
    mock_vfs_reset();
    clock_provider_reset_backend();

    ASSERT_EQ(clock_provider_get_wall_time(NULL), GDIARY_ERR_INVALID_ARG);
    ASSERT_EQ(clock_provider_get_emu_time(NULL), GDIARY_ERR_INVALID_ARG);

    /* Anchor file not found */
    HostWallTime wall;
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_ERR_IO);
    ASSERT_EQ(wall.is_valid, 0);

    /* Year < 1970 edge case */
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 1960, 1, 1, 0, 0, 0);
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_OK);
    ASSERT_EQ(wall.epoch_sec, 0);

    /* RTC hardware failure */
    VirtualEmuTime emu;
    mock_set_fail_rtc(1);
    ASSERT_EQ(clock_provider_get_emu_time(&emu), GDIARY_ERR_IO);
    mock_set_fail_rtc(0);
}

void run_clock_provider_tests(void) {
    RUN_TEST(test_clock_provider_init_and_mock_backend);
    RUN_TEST(test_clock_provider_vfs_backend);
    RUN_TEST(test_clock_provider_errors);
}
