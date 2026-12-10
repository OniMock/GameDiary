#ifndef _PPSSPP_B7_HOMOLOG_H_
#define _PPSSPP_B7_HOMOLOG_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — B7 Automated Homologation Harness
 *
 *  Activated ONLY when ms0:/PSP/COMMON/GameDiary/b7_homolog.enable
 *  is present at boot. Zero overhead and zero behavioral impact
 *  in normal usage.
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "real_clock.h"
#include "tracker_core.h"

#ifdef __cplusplus
extern "C" {
#endif

void b7_homolog_init(void);
int  b7_homolog_is_enabled(void);

/**
 * @brief Polls ms0:/PSP/COMMON/GameDiary/b7_homolog.cmd and drives
 *        active B7 homologation scenarios using real production paths.
 *
 * @return 1 if harness requests a hotkey toggle check, 0 otherwise.
 */
void b7_homolog_tick(u32 now_ms,
                     RealClockContext *rc,
                     TrackerCore *tracker,
                     const DetectedGameInfo *info,
                     int *runtime_state_io,
                     void (*log_fn)(const char *));

#ifdef __cplusplus
}
#endif

#endif /* _PPSSPP_B7_HOMOLOG_H_ */
