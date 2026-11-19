#ifndef _PPSSPP_COMMON_H_
#define _PPSSPP_COMMON_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Production Common Definitions & Status Codes
 * -------------------------------------------------------------
 */

#include <stdint.h>
#include <stddef.h>

#ifndef TESTING
#include <pspkernel.h>
#include <psptypes.h>
#include <pspiofilemgr.h>
#include <psprtc.h>
#else
#include "mock_pspkernel.h"
#endif

/* Return and error codes */
#define GDIARY_OK                       0
#define GDIARY_ERR_GENERIC             -1
#define GDIARY_ERR_INVALID_ARG         -2
#define GDIARY_ERR_NOT_INITIALIZED     -3
#define GDIARY_ERR_IO                  -4
#define GDIARY_ERR_CORRUPT             -5
#define GDIARY_ERR_CHECKSUM            -6
#define GDIARY_ERR_NOMEM               -7
#define GDIARY_ERR_ENOSPC              -8
#define GDIARY_ERR_DESYNC              -9
#define GDIARY_ERR_NOT_FOUND           -10
#define GDIARY_ERR_UNSUPPORTED_VER     -11

/* Journal Magics and Constants */
#define JRNL_RECORD_MAGIC              0x4A524E32U  /* "JRN2" (V2) */
#define JRNL_RECORD_SIZE               64U
#define BACKUP_MANIFEST_MAGIC          0x4241434BU  /* "BACK" */
#define BACKUP_MANIFEST_SIZE           64U
#define MIGRATION_RECEIPT_MAGIC        0x4D494752U  /* "MIGR" */
#define MIGRATION_RECEIPT_SIZE         64U
#define SESSION_COUNTER_MAGIC          0x53455353U  /* "SESS" */
#define SESSION_COUNTER_SIZE           32U
#define CONSOLIDATION_INTENT_MAGIC     0x494E5454U  /* "INTT" */
#define CONSOLIDATION_INTENT_SIZE      64U
#define RESTORE_INTENT_MAGIC           0x52455354U  /* "REST" */
#define RESTORE_INTENT_SIZE            64U
#define CONSOLIDATION_MANIFEST_MAGIC   0x434D414EU  /* "CMAN" */
#define CONSOLIDATION_MANIFEST_SIZE    64U

/* Journal Record V2 Flags */
#define JRNL_FLAG_NOMINAL              0x01U
#define JRNL_FLAG_WALL_UNAVAIL         0x02U
#define JRNL_FLAG_ROLLBACK_RECONCILED  0x04U
#define JRNL_FLAG_TURBO_CLAMP          0x08U
#define JRNL_FLAG_TIME_AMBIGUOUS       0x10U
#define JRNL_FLAG_DISCONTINUITY        0x20U
#define JRNL_FLAG_SEQUENCE_REALIGNED   0x40U
#define JRNL_FLAG_INTER_SESSION_REC    0x44U  /* 0x40 | 0x04 */
#define JRNL_FLAG_EPHEMERAL_SESSION    0x80U

/* Session Degraded Flag */
#define SESSION_DEGRADED_FLAG          0x8000000000000000ULL

/* Transaction States */
#define TX_STATE_NONE                  0x00U
#define TX_STATE_PREPARED              0x01U
#define TX_STATE_COMMITTED             0x02U

#endif /* _PPSSPP_COMMON_H_ */
