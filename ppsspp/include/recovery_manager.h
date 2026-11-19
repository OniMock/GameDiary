#ifndef _RECOVERY_MANAGER_H_
#define _RECOVERY_MANAGER_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Recovery & Database Repair Manager
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "journal_serialization.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RECOVERY_STABLE_GEN    = 0,
    RECOVERY_ROLL_FORWARD  = 1,
    RECOVERY_TIER2_RESTORE = 2,
    RECOVERY_TIER3_REBUILD = 3,
    RECOVERY_CLEAN_INIT    = 4,
    RECOVERY_FAILED        = -1
} RecoveryStatus;

typedef struct {
    RecoveryStatus status;
    u32 generation_id;
    u32 games_count;
    u32 sessions_count;
    char details[128];
} RecoveryResult;

/**
 * @brief Performs boot-time recovery check and repairs database state.
 */
int recovery_manager_check_and_recover(const char *db_dir,
                                       const char *journals_dir,
                                       RecoveryResult *out_result);

#ifdef __cplusplus
}
#endif

#endif /* _RECOVERY_MANAGER_H_ */
