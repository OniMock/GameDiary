/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Production Test Suite Runner
 * -------------------------------------------------------------
 */

#include "test_harness.h"

int g_total_tests = 0;
int g_passed_tests = 0;
int g_failed_tests = 0;

void run_serialization_tests(void);
void run_clock_filter_tests(void);
void run_clock_provider_tests(void);
void run_game_detector_tests(void);
void run_session_manager_tests(void);
void run_journal_engine_tests(void);
void run_rollback_reconciler_tests(void);
void run_persistence_tests(void);
void run_journal_consolidator_tests(void);
void run_recovery_manager_tests(void);
void run_journal_migrator_tests(void);
void run_tracker_core_tests(void);
void run_fuzzing_tests(void);

int main(void) {
    printf("=====================================================\n");
    printf("  GameDiary PPSSPP — Production Test Suite (V6.2/V6.3)\n");
    printf("=====================================================\n\n");

    printf("[1/13] Running Serialization & CRC32 Tests...\n");
    run_serialization_tests();

    printf("\n[2/13] Running Clock Filter 11-State Tests...\n");
    run_clock_filter_tests();

    printf("\n[3/13] Running Clock Provider Tests...\n");
    run_clock_provider_tests();

    printf("\n[4/13] Running Game Detector Tests...\n");
    run_game_detector_tests();

    printf("\n[5/13] Running Session Manager Tests...\n");
    run_session_manager_tests();

    printf("\n[6/13] Running Journal Engine Tests...\n");
    run_journal_engine_tests();

    printf("\n[7/13] Running Rollback Reconciler Tests...\n");
    run_rollback_reconciler_tests();

    printf("\n[8/13] Running Persistence Manager Tests...\n");
    run_persistence_tests();

    printf("\n[9/13] Running Journal Consolidator Tests...\n");
    run_journal_consolidator_tests();

    printf("\n[10/13] Running Recovery Manager Tests...\n");
    run_recovery_manager_tests();

    printf("\n[11/13] Running Journal Migrator Tests...\n");
    run_journal_migrator_tests();

    printf("\n[12/13] Running Tracker Core Tests...\n");
    run_tracker_core_tests();

    printf("\n[13/13] Running Fuzzing Tests...\n");
    run_fuzzing_tests();

    printf("\n=====================================================\n");
    printf("  Test Summary: Total=%d | Passed=%d | Failed=%d\n",
           g_total_tests, g_passed_tests, g_failed_tests);
    printf("=====================================================\n");

    if (g_failed_tests == 0) {
        printf("ALL TESTS PASSED WITH 100%% SUCCESS!\n");
        return 0;
    } else {
        printf("FAILURES DETECTED: %d test(s) failed!\n", g_failed_tests);
        return 1;
    }
}
