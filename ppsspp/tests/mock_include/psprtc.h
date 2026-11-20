#ifndef _PSPRTC_H_
#define _PSPRTC_H_
#include "mock_pspkernel.h"

static inline int sceRtcConvertUtcToLocalTime(const u64 *utc, u64 *local) {
    if (local && utc) *local = *utc;
    return 0;
}

static inline u32 sceRtcGetTickResolution(void) {
    return 1000000;
}

#endif
