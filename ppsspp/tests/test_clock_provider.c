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

    /* Year < 1970 edge case (invalid for Model C civil clock) */
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 1960, 1, 1, 0, 0, 0);
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_ERR_IO);
    ASSERT_EQ(wall.is_valid, 0);
    ASSERT_EQ(wall.epoch_sec, 0);

    /* RTC hardware failure */
    VirtualEmuTime emu;
    mock_set_fail_rtc(1);
    ASSERT_EQ(clock_provider_get_emu_time(&emu), GDIARY_ERR_IO);
    mock_set_fail_rtc(0);
}

TEST_CASE(test_clock_provider_probe_write_and_close_paths) {
    mock_vfs_reset();
    clock_provider_reset_backend();
    clock_provider_init("ms0:/PSP/SYSTEM/ppsspp_clock.tmp");

    HostWallTime wall;
    mock_set_simulated_tick(1000000ULL);

    /* 1. Write succeeds and close succeeds */
    memset(&wall, 0xAA, sizeof(wall));
    ASSERT_EQ(clock_provider_probe_wall_time(&wall), GDIARY_OK);
    ASSERT_EQ(wall.is_valid, 1);
    ASSERT_EQ(wall.year, 2026);
    ASSERT_TRUE(wall.epoch_sec > 0);

    /* 2. Write fails (> MAX_VFS_FDS times to prove sceIoClose always runs) and close succeeds */
    for (int i = 0; i < 40; i++) {
        memset(&wall, 0xAA, sizeof(wall));
        mock_set_fail_write(1);
        ASSERT_EQ(clock_provider_probe_wall_time(&wall), GDIARY_ERR_IO);
        ASSERT_EQ(wall.is_valid, 0);
        ASSERT_EQ(wall.year, 0);
        ASSERT_EQ(wall.epoch_sec, 0);
    }

    /* Confirm no FD leak occurred across all 40 write failures */
    ASSERT_EQ(clock_provider_probe_wall_time(&wall), GDIARY_OK);
    ASSERT_EQ(wall.is_valid, 1);

    /* 3. Write succeeds and close fails on newly written anchor */
    memset(&wall, 0xAA, sizeof(wall));
    mock_set_fail_close(1);
    ASSERT_EQ(clock_provider_probe_wall_time(&wall), GDIARY_ERR_IO);
    ASSERT_EQ(wall.is_valid, 0);
    ASSERT_EQ(wall.year, 0);
    ASSERT_EQ(wall.month, 0);
    ASSERT_EQ(wall.day, 0);
    ASSERT_EQ(wall.hour, 0);
    ASSERT_EQ(wall.minute, 0);
    ASSERT_EQ(wall.second, 0);
    ASSERT_EQ(wall.microsecond, 0);
    ASSERT_EQ(wall.epoch_sec, 0);

    /* 4. Preexisting anchor with valid pinned mtime and close fails: stale mtime MUST be rejected */
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 21, 45, 30);
    memset(&wall, 0x55, sizeof(wall));
    mock_set_fail_close(1);
    ASSERT_EQ(clock_provider_probe_wall_time(&wall), GDIARY_ERR_IO);
    ASSERT_EQ(wall.is_valid, 0);
    ASSERT_EQ(wall.year, 0);
    ASSERT_EQ(wall.epoch_sec, 0);

    /* Subsequent probe with working close reads valid anchor again */
    ASSERT_EQ(clock_provider_probe_wall_time(&wall), GDIARY_OK);
    ASSERT_EQ(wall.is_valid, 1);
    ASSERT_EQ(wall.year, 2026);
    ASSERT_EQ(wall.minute, 45);
    ASSERT_EQ(wall.second, 30);
}

TEST_CASE(test_clock_provider_gregorian_calendar_and_microseconds) {
    /* Midnight rollover: 2026-11-18 23:59:59 -> 2026-11-19 00:00:00 */
    u64 t1 = clock_provider_civil_to_epoch_us(2026, 11, 18, 23, 59, 59, 0);
    u64 t2 = clock_provider_civil_to_epoch_us(2026, 11, 19, 0, 0, 0, 0);
    ASSERT_EQ(t2 - t1, 1000000ULL);

    /* Non-leap year Feb 28 -> Mar 01 (2026) */
    u64 f28 = clock_provider_civil_to_epoch_us(2026, 2, 28, 23, 59, 59, 0);
    u64 m01 = clock_provider_civil_to_epoch_us(2026, 3, 1, 0, 0, 0, 0);
    ASSERT_EQ(m01 - f28, 1000000ULL);

    /* Leap year Feb 28 -> Feb 29 -> Mar 01 (2024) */
    u64 l28 = clock_provider_civil_to_epoch_us(2024, 2, 28, 23, 59, 59, 0);
    u64 l29 = clock_provider_civil_to_epoch_us(2024, 2, 29, 0, 0, 0, 0);
    u64 l30 = clock_provider_civil_to_epoch_us(2024, 3, 1, 0, 0, 0, 0);
    ASSERT_EQ(l29 - l28, 1000000ULL);
    ASSERT_EQ(l30 - l29, 86400000000ULL);

    /* Month/Year rollover: 2026-04-30 -> 2026-05-01 and 2026-12-31 -> 2027-01-01 */
    u64 a30 = clock_provider_civil_to_epoch_us(2026, 4, 30, 23, 59, 59, 0);
    u64 m1  = clock_provider_civil_to_epoch_us(2026, 5, 1, 0, 0, 0, 0);
    ASSERT_EQ(m1 - a30, 1000000ULL);

    u64 d31 = clock_provider_civil_to_epoch_us(2026, 12, 31, 23, 59, 59, 999999);
    u64 j01 = clock_provider_civil_to_epoch_us(2027, 1, 1, 0, 0, 0, 0);
    ASSERT_EQ(j01 - d31, 1ULL);

    /* Microsecond preservation: 1 us, 10 ms (exFAT), 0 (Linux/SAF) */
    u64 u1  = clock_provider_civil_to_epoch_us(2026, 11, 18, 12, 0, 0, 1);
    u64 u10 = clock_provider_civil_to_epoch_us(2026, 11, 18, 12, 0, 0, 10000);
    u64 u0  = clock_provider_civil_to_epoch_us(2026, 11, 18, 12, 0, 0, 0);
    ASSERT_EQ(u1 - u0, 1ULL);
    ASSERT_EQ(u10 - u0, 10000ULL);
}

TEST_CASE(test_b5_wall_to_unix_utc_and_dst) {
    mock_vfs_reset();
    clock_provider_reset_backend();
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);

    HostWallTime wall;

    /* 1. UTC-3: 2026-11-26 12:49:01 local -> 15:49:01 UTC */
    mock_set_tz_offset_s(-10800);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 12, 49, 1);
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_OK);
    u32 utc_m3 = clock_provider_wall_to_unix_ts(&wall);
    u32 expected_utc = (u32)(clock_provider_civil_to_epoch_us(2026, 11, 26, 15, 49, 1, 0) / 1000000ULL);
    ASSERT_EQ(utc_m3, expected_utc);

    /* 2. UTC+0: 2026-11-26 15:49:01 local -> 15:49:01 UTC */
    mock_set_tz_offset_s(0);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 26, 15, 49, 1);
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_OK);
    ASSERT_EQ(clock_provider_wall_to_unix_ts(&wall), expected_utc);

    /* 3. UTC+9: 2026-11-27 00:49:01 local -> 2026-11-26 15:49:01 UTC */
    mock_set_tz_offset_s(9 * 3600);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 27, 0, 49, 1);
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_OK);
    ASSERT_EQ(clock_provider_wall_to_unix_ts(&wall), expected_utc);

    /* 4. DST transition (EST UTC-5 -> EDT UTC-4 at 2026-03-08 02:00 local) */
    u64 dst_thresh_us = clock_provider_civil_to_epoch_us(2026, 3, 8, 2, 0, 0, 0) + 62135596800000000ULL;
    mock_set_tz_offset_s(-5 * 3600);
    mock_set_dst_rule(dst_thresh_us, -4 * 3600);

    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 3, 8, 1, 30, 0);
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_OK);
    u32 before_dst = clock_provider_wall_to_unix_ts(&wall);

    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 3, 8, 3, 30, 0);
    ASSERT_EQ(clock_provider_get_wall_time(&wall), GDIARY_OK);
    u32 after_dst = clock_provider_wall_to_unix_ts(&wall);

    /* 01:30 EST -> 03:30 EDT is exactly 1 real hour (3600s), not 7200s! */
    ASSERT_EQ(after_dst - before_dst, 3600U);

    mock_set_tz_offset_s(0);
}

TEST_CASE(test_clock_provider_bounds_and_utc_fallback) {
    mock_vfs_reset();
    mock_set_fail_rtc(0);
    mock_set_tz_offset_s(0);

    /* Invalid calendar bounds return 0 */
    ASSERT_EQ(clock_provider_civil_to_epoch_us(1969, 12, 31, 23, 59, 59, 0), 0ULL);
    ASSERT_EQ(clock_provider_civil_to_epoch_us(2026, 0, 1, 0, 0, 0, 0), 0ULL);
    ASSERT_EQ(clock_provider_civil_to_epoch_us(2026, 13, 1, 0, 0, 0, 0), 0ULL);
    ASSERT_EQ(clock_provider_civil_to_epoch_us(2026, 1, 0, 0, 0, 0, 0), 0ULL);
    ASSERT_EQ(clock_provider_civil_to_epoch_us(2026, 1, 32, 0, 0, 0, 0), 0ULL);
    ASSERT_EQ(clock_provider_civil_to_epoch_us(2026, 1, 1, 24, 0, 0, 0), 0ULL);
    ASSERT_EQ(clock_provider_civil_to_epoch_us(2026, 1, 1, 0, 60, 0, 0), 0ULL);
    ASSERT_EQ(clock_provider_civil_to_epoch_us(2026, 1, 1, 0, 0, 60, 0), 0ULL);

    /* Microsecond >= 1000000 clamps to 0 */
    u64 base_us = clock_provider_civil_to_epoch_us(2026, 1, 1, 0, 0, 0, 0);
    ASSERT_EQ(clock_provider_civil_to_epoch_us(2026, 1, 1, 0, 0, 0, 1500000U), base_us);

    /* wall_to_unix_ts invalid args & invalid wall date (exercises wall_to_epoch_us) */
    ASSERT_EQ(clock_provider_wall_to_unix_ts(NULL), 0U);
    HostWallTime bad_wall;
    memset(&bad_wall, 0, sizeof(bad_wall));
    bad_wall.is_valid = 0;
    ASSERT_EQ(clock_provider_wall_to_unix_ts(&bad_wall), 0U);
    bad_wall.is_valid = 1;
    bad_wall.year = 2026;
    bad_wall.month = 0; /* triggers local_us == 0 && wall->year > 1970 */
    ASSERT_EQ(clock_provider_wall_to_unix_ts(&bad_wall), 0U);

    /* Fallback path in wall_to_unix_ts when sceRtcConvertLocalTimeToUTC fails */
    HostWallTime ok_wall;
    memset(&ok_wall, 0, sizeof(ok_wall));
    ok_wall.is_valid = 1;
    ok_wall.year = 2026; ok_wall.month = 6; ok_wall.day = 1;
    ok_wall.hour = 12; ok_wall.minute = 0; ok_wall.second = 0;
    mock_set_fail_rtc(1);
    u32 utc_fb = clock_provider_wall_to_unix_ts(&ok_wall);
    ASSERT_TRUE(utc_fb > 1700000000U);
    mock_set_fail_rtc(0);

    /* VFS probe open & write failures (L140-142 & L149) */
    clock_provider_init("ms0:/probe_werr.tmp");
    mock_set_fail_open(1);
    ASSERT_EQ(clock_provider_probe_wall_time(&ok_wall), GDIARY_ERR_IO);
    mock_set_fail_open(0);
    mock_set_fail_write(1);
    ASSERT_EQ(clock_provider_probe_wall_time(&ok_wall), GDIARY_ERR_IO);
    mock_set_fail_write(0);
    clock_provider_reset_backend();
    clock_provider_init("ms0:/PSP/SYSTEM/ppsspp_clock.tmp");
}

void run_clock_provider_tests(void) {
    RUN_TEST(test_clock_provider_init_and_mock_backend);
    RUN_TEST(test_clock_provider_vfs_backend);
    RUN_TEST(test_clock_provider_errors);
    RUN_TEST(test_clock_provider_probe_write_and_close_paths);
    RUN_TEST(test_clock_provider_gregorian_calendar_and_microseconds);
    RUN_TEST(test_b5_wall_to_unix_utc_and_dst);
    RUN_TEST(test_clock_provider_bounds_and_utc_fallback);
}
