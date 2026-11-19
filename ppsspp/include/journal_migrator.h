#ifndef _JOURNAL_MIGRATOR_H_
#define _JOURNAL_MIGRATOR_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — V1 to V2 Journal Migration Engine
 * -------------------------------------------------------------
 */

#include "ppsspp_common.h"
#include "journal_serialization.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Checks if legacy V1 journal exists and migration is pending.
 */
int journal_migrator_check_needed(const char *legacy_path, const char *receipt_path);

/**
 * @brief Executes migration from V1 journal to per-game V2 journals.
 */
int journal_migrator_run(const char *legacy_path,
                         const char *journals_dir,
                         const char *receipt_path,
                         MigrationReceipt *out_receipt);

#ifdef __cplusplus
}
#endif

#endif /* _JOURNAL_MIGRATOR_H_ */
