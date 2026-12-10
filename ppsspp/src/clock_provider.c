/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Clock Provider Implementation
 * -------------------------------------------------------------
 */

#include "clock_provider.h"
#include "common/utils.h"
#include <psprtc.h>
#include <string.h>
#include <time.h>

#define SONY_RTC_UNIX_EPOCH_OFFSET_US 62135596800000000ULL

static char s_anchor_path[128] = "ms0:/PSP/SYSTEM/ppsspp_clock.tmp";
static ClockGetWallTimeFn s_mock_wall_fn = NULL;
static ClockGetEmuTimeFn  s_mock_emu_fn  = NULL;

void clock_provider_init(const char *anchor_file_path) {
    if (anchor_file_path && anchor_file_path[0] != '\0') {
        strncpy(s_anchor_path, anchor_file_path, sizeof(s_anchor_path) - 1);
        s_anchor_path[sizeof(s_anchor_path) - 1] = '\0';
    }
}

void clock_provider_set_mock_backend(ClockGetWallTimeFn wall_fn, ClockGetEmuTimeFn emu_fn) {
    s_mock_wall_fn = wall_fn;
    s_mock_emu_fn  = emu_fn;
}

void clock_provider_reset_backend(void) {
    s_mock_wall_fn = NULL;
    s_mock_emu_fn  = NULL;
}

/* Pure Gregorian calendar conversion (Howard Hinnant's days_from_civil) — independent of newlib TZ/DST */
u64 clock_provider_civil_to_epoch_us(u16 year, u8 month, u8 day, u8 hour, u8 min, u8 sec, u32 microsecond) {
    if (year < 1970 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour > 23 || min > 59 || sec > 59) {
        return 0;
    }
    s64 y = (s64)year - (month <= 2 ? 1 : 0);
    s64 m = (s64)month;
    s64 d = (s64)day;
    s64 era = (y >= 0 ? y : y - 399) / 400;
    u32 yoe = (u32)(y - era * 400);
    u32 doy = (153U * (u32)(m > 2 ? m - 3 : m + 9) + 2U) / 5U + (u32)d - 1U;
    u32 doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    s64 days = era * 146097LL + (s64)doe - 719468LL;
    if (days < 0) return 0;

    u64 secs = (u64)days * 86400ULL + (u64)hour * 3600ULL + (u64)min * 60ULL + (u64)sec;
    u32 us = (microsecond < 1000000U) ? microsecond : 0U;
    return secs * 1000000ULL + (u64)us;
}

u32 clock_provider_wall_to_unix_ts(const HostWallTime *wall) {
    if (!wall || !wall->is_valid) {
        return 0;
    }

    u64 local_us = clock_provider_civil_to_epoch_us(wall->year, wall->month, wall->day,
                                                    wall->hour, wall->minute, wall->second, 0);
    if (local_us == 0 && wall->year > 1970) {
        return 0;
    }

    /*
     * HostWallTime from sceIoGetstat represents local civil wall time.
     * Convert the specific civil instant to UTC via sceRtcConvertLocalTimeToUTC
     * so the timezone/DST offset matches that civil timestamp (rather than assuming
     * today's offset applies to historical dates).
     * Known limitation: HostWallTime carries no is_dst flag; ambiguous fall-back
     * or non-existent spring-forward DST local times follow the host/PPSSPP RTC rule.
     */
    u64 local_tick = local_us + SONY_RTC_UNIX_EPOCH_OFFSET_US;
    u64 utc_tick = 0;
    if (sceRtcConvertLocalTimeToUTC(&local_tick, &utc_tick) == 0 &&
        utc_tick >= SONY_RTC_UNIX_EPOCH_OFFSET_US) {
        return (u32)((utc_tick - SONY_RTC_UNIX_EPOCH_OFFSET_US) / 1000000ULL);
    }

    /* Fallback if sceRtcConvertLocalTimeToUTC fails: apply current TZ offset once */
    s64 local_sec = (s64)(local_us / 1000000ULL);
    s64 utc_sec = local_sec - (s64)utils_get_timezone_offset_seconds();
    return (utc_sec > 0) ? (u32)utc_sec : 0U;
}

int clock_provider_get_wall_time(HostWallTime *out_time) {
    if (!out_time) return GDIARY_ERR_INVALID_ARG;
    memset(out_time, 0, sizeof(HostWallTime));

    if (s_mock_wall_fn) {
        return s_mock_wall_fn(s_anchor_path, out_time);
    }

    SceIoStat stat;
    memset(&stat, 0, sizeof(stat));
    int res = sceIoGetstat(s_anchor_path, &stat);
    if (res < 0) {
        out_time->is_valid = 0;
        return GDIARY_ERR_IO;
    }

    out_time->year        = stat.sce_st_mtime.year;
    out_time->month       = (u8)stat.sce_st_mtime.month;
    out_time->day         = (u8)stat.sce_st_mtime.day;
    out_time->hour        = (u8)stat.sce_st_mtime.hour;
    out_time->minute      = (u8)stat.sce_st_mtime.minute;
    out_time->second      = (u8)stat.sce_st_mtime.second;
    out_time->microsecond = stat.sce_st_mtime.microsecond;

    if (out_time->year < 1970 || out_time->month < 1 || out_time->month > 12 ||
        out_time->day < 1 || out_time->day > 31 ||
        out_time->hour > 23 || out_time->minute > 59 || out_time->second > 59) {
        out_time->is_valid = 0;
        return GDIARY_ERR_IO;
    }

    out_time->is_valid = 1;
    u64 us = clock_provider_civil_to_epoch_us(out_time->year, out_time->month,
                                              out_time->day, out_time->hour,
                                              out_time->minute, out_time->second,
                                              out_time->microsecond);
    out_time->epoch_sec = us / 1000000ULL;
    return GDIARY_OK;
}

int clock_provider_probe_wall_time(HostWallTime *out_time) {
    if (!out_time) return GDIARY_ERR_INVALID_ARG;

    if (s_mock_wall_fn) {
        memset(out_time, 0, sizeof(HostWallTime));
        return s_mock_wall_fn(s_anchor_path, out_time);
    }

    /* Write 1 byte so Windows, Linux/POSIX and Android SAF all update st_mtime */
    SceUID fd = sceIoOpen(s_anchor_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        memset(out_time, 0, sizeof(HostWallTime));
        out_time->is_valid = 0;
        return GDIARY_ERR_IO;
    }
    u8 marker = 0x01;
    int wr = sceIoWrite(fd, &marker, 1);
    int close_res = sceIoClose(fd);
    if (wr != 1 || close_res < 0) {
        memset(out_time, 0, sizeof(HostWallTime));
        out_time->is_valid = 0;
        return GDIARY_ERR_IO;
    }

    return clock_provider_get_wall_time(out_time);
}

int clock_provider_get_emu_time(VirtualEmuTime *out_time) {
    if (!out_time) return GDIARY_ERR_INVALID_ARG;
    memset(out_time, 0, sizeof(VirtualEmuTime));

    if (s_mock_emu_fn) {
        return s_mock_emu_fn(out_time);
    }

    u64 tick = 0;
    int res = sceRtcGetCurrentTick(&tick);
    if (res >= 0) {
        out_time->emu_time_us = tick;
        return GDIARY_OK;
    }
    return GDIARY_ERR_IO;
}
