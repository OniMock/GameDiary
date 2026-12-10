#ifndef _PSPRTC_H_
#define _PSPRTC_H_
#include "mock_pspkernel.h"

static inline int sceRtcConvertUtcToLocalTime(const u64 *utc, u64 *local) {
    if (!utc || !local) return -1;
    s64 off = (s64)mock_tz_get_current_offset_s() * 1000000LL;
    *local = (u64)((s64)(*utc) + off);
    return 0;
}

static inline int sceRtcConvertLocalTimeToUTC(const u64 *local, u64 *utc) {
    if (!local || !utc) return -1;
    s64 off = (s64)mock_tz_get_offset_for_local_tick(*local) * 1000000LL;
    *utc = (u64)((s64)(*local) - off);
    return 0;
}

static inline u32 sceRtcGetTickResolution(void) {
    return 1000000;
}

#endif
