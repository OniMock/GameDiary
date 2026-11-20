#ifndef _PSPKERNEL_H_
#define _PSPKERNEL_H_
#include "mock_pspkernel.h"

static inline int sceKernelDelayThread(u32 usec) {
    (void)usec;
    return 0;
}

static inline int sceKernelDevkitVersion(void) {
    return 0x06060110;
}

#endif
