#ifndef _POC_TESTS_H_
#define _POC_TESTS_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Proof of Concept Test Harness
 * -------------------------------------------------------------
 */

#include <psptypes.h>
#include <pspiofilemgr.h>
#include "ppsspp_journal.h"

#define POC_LOG_PATH "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_validation.log"
#define POC_JOURNAL_PATH "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_journal.dat"
#define POC_LIVE_JOURNAL_PATH "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_live_journal.dat"
#define POC_TELEMETRY_LOG_PATH "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_telemetry.log"
#define POC_TIME_PROBE_PATH "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_time_probe.dat"
#define POC_TIME_EXP_LOG_PATH "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_time_experiment.log"

typedef struct {
    int test_id;
    const char *name;
    int passed;
    char details[128];
} PocTestResult;

typedef struct {
    char disc_id[16];
    char title[128];
    char category[8];
    int valid;
} SfoMetadata;

typedef struct {
    char game_id[32];
    char title[128];
    int is_iso;
    int is_excluded;
} GameIdentity;

/**
 * @brief Runs all technical validation tests inside PPSSPP.
 */
void poc_run_all_tests(void);

// SFO Parser and Game Identification
int poc_parse_sfo(const char *path, SfoMetadata *meta);
int poc_identify_current_game(GameIdentity *ident);

// Live Heartbeat Routine called by the worker thread
void poc_heartbeat_init(void);
void poc_heartbeat_tick(void);
void poc_experiment_host_time_tick(u32 sample);

// Journal recovery and Unix timestamp utilities
int poc_recover_journal(const char *path, JournalRecord *out_rec, SceOff *out_valid_bytes, int auto_repair);
u32 poc_get_unix_timestamp(void);

// Individual test routines
int poc_test_emulator_detection(char *details, int max_len);
int poc_test_ms0_filesystem_io(char *details, int max_len);
int poc_test_disc0_sfo_probing(char *details, int max_len);
int poc_test_homebrew_identification(char *details, int max_len);
int poc_test_dual_clock_telemetry(char *details, int max_len);
int poc_test_journal_persistence_and_recovery(char *details, int max_len);
int poc_test_journal_recovery_advanced(char *details, int max_len);
int poc_test_unix_timestamp(char *details, int max_len);

#endif // _POC_TESTS_H_
