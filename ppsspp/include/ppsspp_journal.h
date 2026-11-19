#ifndef _PPSSPP_JOURNAL_H_
#define _PPSSPP_JOURNAL_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Append-Only Journal Definitions
 *
 *  Provides the 32-byte JournalRecord structure and definitions
 *  used for live tracking immune to Save State rollbacks and
 *  abrupt process termination.
 * -------------------------------------------------------------
 */

#include "common/db_schema.h"

// Dedicated journal constants for PPSSPP
#define JOURNAL_DAT "journal.dat"
#define JOURNAL_MAGIC 0x4A524E4C  /* "JRNL" */
#define JOURNAL_FLAG_NORMAL 0x01
#define JOURNAL_FLAG_SESSION_END 0x02
#define JOURNAL_FLAG_ROLLBACK_RECONCILED 0x04

#pragma pack(push, 1)

/**
 * @brief Append-Only Journal record (exactly 32 bytes).
 * Used for live slice tracking immune to Save State rollbacks and unexpected termination.
 */
typedef struct {
  u32 magic;          // 0x4A524E4C ("JRNL")
  u32 session_id;     // Random token generated at module_start
  u32 seq_num;        // Monotonically increasing index (1, 2, 3...)
  u32 game_uid;       // CRC32 of game_id
  u32 slice_duration; // Active seconds played in this slice (e.g. 30s)
  u32 timestamp;      // Host UNIX epoch when slice completed
  u32 flags;          // 0x01 = normal slice, 0x02 = session end, 0x04 = rollback reconciled
  u32 checksum;       // CRC32 of preceding 28 bytes
} __attribute__((packed, aligned(4))) JournalRecord;

#pragma pack(pop)

#endif // _PPSSPP_JOURNAL_H_
