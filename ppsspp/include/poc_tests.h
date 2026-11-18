#ifndef _POC_TESTS_H_
#define _POC_TESTS_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Proof of Concept Test Harness
 * -------------------------------------------------------------
 */

#include <psptypes.h>

#define POC_LOG_PATH "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_validation.log"
#define POC_JOURNAL_PATH "ms0:/PSP/SAVEDATA/GAMEDIARY/poc_journal.dat"

typedef struct {
    int test_id;
    const char *name;
    int passed;
    char details[128];
} PocTestResult;

/**
 * @brief Runs all technical validation tests inside PPSSPP.
 */
void poc_run_all_tests(void);

// Individual test routines
int poc_test_emulator_detection(char *details, int max_len);
int poc_test_ms0_filesystem_io(char *details, int max_len);
int poc_test_disc0_sfo_probing(char *details, int max_len);
int poc_test_homebrew_identification(char *details, int max_len);
int poc_test_dual_clock_telemetry(char *details, int max_len);
int poc_test_journal_persistence_and_recovery(char *details, int max_len);

#endif // _POC_TESTS_H_
