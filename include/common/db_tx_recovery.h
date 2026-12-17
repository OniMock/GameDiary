#ifndef _DB_TX_RECOVERY_H_
#define _DB_TX_RECOVERY_H_

/**
 * -------------------------------------------------------------
 *  GameDiary — Shared Transactional Import & Recovery Coordinator
 * -------------------------------------------------------------
 *  Zero-heap, C99 portable transaction coordinator shared between
 *  the GameDiary Homebrew application and the PPSSPP PRX plugin.
 */

#include <stddef.h>
#include <stdint.h>
#include "common/db_schema.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Transaction states (matches ppsspp_common.h TX_STATE_*) */
#define DB_TX_STATE_NONE       0x00U
#define DB_TX_STATE_PREPARED   0x01U
#define DB_TX_STATE_COMMITTED  0x02U

/* Shared coordinator result codes */
#define DB_TX_OK               0
#define DB_TX_NONE             1   /* No pending transaction */
#define DB_TX_ABORTED_OLD      2   /* Uncommitted tx aborted; old DB preserved */
#define DB_TX_ROLLED_FORWARD   3   /* Committed tx completed; new DB active */
#define DB_TX_ROLLED_BACK_OLD  4   /* Committed tx rolled back to verified old DB */

#define DB_TX_ERR_INVALID_ARG     -2
#define DB_TX_ERR_IO              -4
#define DB_TX_ERR_CORRUPT         -5
#define DB_TX_ERR_CHECKSUM        -6
#define DB_TX_ERR_NOMEM           -7
#define DB_TX_ERR_ENOSPC          -8
#define DB_TX_ERR_NOT_FOUND       -10
#define DB_TX_ERR_UNSUPPORTED_VER -11
#define DB_TX_ERR_AMBIGUOUS       -12

/* Definitive 64-byte ImportIntent layout (explicit LE serialization, zero padding) */
typedef struct {
    u32 intent_magic;          /* [0..3]   0x494D5054 ("IMPT") */
    u16 format_version;        /* [4..5]   1 */
    u16 intent_size;           /* [6..7]   64 */
    u32 tx_id;                 /* [8..11]  Non-zero transaction ID binding intent & commit */
    u8  transaction_state;     /* [12]     TX_STATE_PREPARED (1) | TX_STATE_COMMITTED (2) */
    u8  has_preimport_backup;  /* [13]     0 = no previous DB, 1 = *.preimport.bak verified */
    u8  reserved_flags[2];     /* [14..15] 0 */
    u32 games_tmp_crc;         /* [16..19] IEEE 802.3 CRC32 of games.import.tmp */
    u32 sessions_tmp_crc;      /* [20..23] IEEE 802.3 CRC32 of sessions.import.tmp */
    u32 games_tmp_size;        /* [24..27] Exact byte size of games.import.tmp */
    u32 sessions_tmp_size;     /* [28..31] Exact byte size of sessions.import.tmp */
    u32 pre_games_crc;         /* [32..35] IEEE 802.3 CRC32 of games.preimport.bak */
    u32 pre_sessions_crc;      /* [36..39] IEEE 802.3 CRC32 of sessions.preimport.bak */
    u32 pre_games_size;        /* [40..43] Exact byte size of games.preimport.bak */
    u32 pre_sessions_size;     /* [44..47] Exact byte size of sessions.preimport.bak */
    u64 creation_timestamp;    /* [48..55] Unix timestamp of transaction creation */
    u32 target_gen_id;         /* [56..59] Strictly monotonic generation ID (>= 1) */
    u32 checksum;              /* [60..63] IEEE 802.3 CRC32 over bytes [0..59] */
} ImportIntent;

/* Compile-time size verification (portable C99 negative-array-size check) */
typedef char db_tx_import_intent_size_check[(sizeof(ImportIntent) == 64) ? 1 : -1];

typedef struct {
    u32 generation_id;
    u32 games_count;
    u32 sessions_count;
    char details[128];
} DbTxRecoveryInfo;

/* Standard IEEE 802.3 CRC32 (shared implementation) */
u32  db_tx_crc32_le(u32 seed, const void *buf, size_t len);

/* Explicit Little-Endian serialization for ImportIntent (64 bytes) */
void db_tx_import_intent_pack(const ImportIntent *src, u8 out[64]);
int  db_tx_import_intent_unpack(const u8 in[64], ImportIntent *dst);

/* Compute file CRC32 + exact size in streaming (zero malloc).
 * Returns DB_TX_OK, DB_TX_ERR_NOT_FOUND, or DB_TX_ERR_IO. */
int  db_tx_calc_file_crc(const char *path, u32 *out_crc, u32 *out_size);

/* Zero-malloc structural validation of a (games.dat, sessions.dat) pair.
 * Validates primary/trailing headers, FNV-1a checksum, file sizes, next_uid,
 * non-empty game_id, duplicate UIDs (2KB sliding-window bitset), sessions
 * alignment, duration sanity, and 100% referential integrity. */
int  db_tx_validate_database_pair(const char *games_path,
                                  const char *sessions_path,
                                  GameRegistryHeader *out_header,
                                  u32 *out_sess_crc,
                                  u32 *out_sess_count,
                                  char *reason_buf,
                                  size_t reason_size);

/* Allocate strictly monotonic target_gen_id across manifests, games.dat, and
 * existing games.gen_<K>.bak / sessions.gen_<K>.bak. Rejects UINT32_MAX overflow. */
int  db_tx_allocate_target_gen(const char *db_dir, u32 *out_target_gen);

/* Snapshot existing games.dat + sessions.dat into *.preimport.bak before staging.
 * Populates out_intent->has_preimport_backup and pre_* CRC/size fields. */
int  db_tx_snapshot_preimport(const char *db_dir, ImportIntent *out_intent);

/* Safely clean up staging files (*.import.tmp and *.preimport.bak) ONLY when
 * no import.intent or import.commit exists on disk. Never removes backups
 * needed by a PREPARED or COMMITTED transaction. */
int  db_tx_abort_staging(const char *db_dir);

/* Validate staged *.import.tmp, write PREPARED (import.intent) -> COMMITTED (import.commit),
 * promote *.dat with PAIR_GATE, purge pre-import journals/intents, execute
 * BINDING_GENERATION (B1-B5), and finalize (F1-F5). */
int  db_tx_execute_staged_import(const char *db_dir,
                                 const char *journals_dir,
                                 ImportIntent *intent,
                                 DbTxRecoveryInfo *out_info);

/* Reconcile any pending import.commit / import.intent transaction. */
int  db_tx_recover_import(const char *db_dir,
                          const char *journals_dir,
                          DbTxRecoveryInfo *out_info);

/* Reconcile any pending consolidation.intent transaction (roll-forward or abort). */
int  db_tx_reconcile_consolidation_intent(const char *db_dir,
                                          DbTxRecoveryInfo *out_info);

/* Master coordinator: runs import recovery (priority 1) then consolidation.intent (priority 2).
 * Returns DB_TX_NONE if nothing was pending, DB_TX_ROLLED_FORWARD / DB_TX_ABORTED_OLD /
 * DB_TX_ROLLED_BACK_OLD on successful recovery, or < 0 (DB_TX_ERR_IO / DB_TX_ERR_AMBIGUOUS /
 * DB_TX_ERR_CORRUPT) when caller MUST enter SAFE_DORMANT without overwriting anything. */
int  db_tx_reconcile_pending(const char *db_dir,
                             const char *journals_dir,
                             DbTxRecoveryInfo *out_info);

#ifdef __cplusplus
}
#endif

#endif /* _DB_TX_RECOVERY_H_ */
