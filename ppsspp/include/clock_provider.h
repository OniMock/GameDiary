#ifndef _CLOCK_PROVIDER_H_
#define _CLOCK_PROVIDER_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Clock Provider Interface
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    u16 year;
    u8  month;
    u8  day;
    u8  hour;
    u8  minute;
    u8  second;
    u8  is_valid; /* 1 if valid wall time, 0 if unavailable */
    u32 microsecond;
    u64 epoch_sec;
} HostWallTime;

typedef struct {
    u64 emu_time_us;
} VirtualEmuTime;

/* Function pointer types for backend injection (enabling 100% branch testability) */
typedef int (*ClockGetWallTimeFn)(const char *anchor, HostWallTime *out_time);
typedef int (*ClockGetEmuTimeFn)(VirtualEmuTime *out_time);

/* Public API */
void clock_provider_init(const char *anchor_file_path);
int  clock_provider_get_wall_time(HostWallTime *out_time);
int  clock_provider_probe_wall_time(HostWallTime *out_time);
int  clock_provider_get_emu_time(VirtualEmuTime *out_time);
u64  clock_provider_civil_to_epoch_us(u16 year, u8 month, u8 day, u8 hour, u8 min, u8 sec, u32 microsecond);
u32  clock_provider_wall_to_unix_ts(const HostWallTime *wall);

/* Testability / Mock injection */
void clock_provider_set_mock_backend(ClockGetWallTimeFn wall_fn, ClockGetEmuTimeFn emu_fn);
void clock_provider_reset_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* _CLOCK_PROVIDER_H_ */
