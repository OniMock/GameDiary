/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Clock Provider Implementation
 * -------------------------------------------------------------
 */

#include "clock_provider.h"
#include <string.h>
#include <time.h>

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

static u64 convert_datetime_to_epoch(u16 year, u8 month, u8 day, u8 hour, u8 min, u8 sec) {
    struct tm t;
    if (year < 1970) return 0;
    memset(&t, 0, sizeof(t));
    t.tm_year = year - 1900;
    t.tm_mon  = month - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min  = min;
    t.tm_sec  = sec;
    t.tm_isdst = -1;
    time_t ep = mktime(&t);
    return (ep > 0) ? (u64)ep : 0;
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

    out_time->year   = stat.sce_st_mtime.year;
    out_time->month  = (u8)stat.sce_st_mtime.month;
    out_time->day    = (u8)stat.sce_st_mtime.day;
    out_time->hour   = (u8)stat.sce_st_mtime.hour;
    out_time->minute = (u8)stat.sce_st_mtime.minute;
    out_time->second = (u8)stat.sce_st_mtime.second;
    out_time->is_valid = 1;
    out_time->epoch_sec = convert_datetime_to_epoch(out_time->year, out_time->month,
                                                    out_time->day, out_time->hour,
                                                    out_time->minute, out_time->second);
    return GDIARY_OK;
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
