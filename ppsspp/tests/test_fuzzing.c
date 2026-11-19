/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Fuzzing & Robustness Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "journal_serialization.h"
#include "game_detector.h"

static u32 lcg_rand(u32 *seed) {
    *seed = (*seed * 1103515245U + 12345U) & 0x7FFFFFFFU;
    return *seed;
}

TEST_CASE(test_fuzzing_binary_parsers) {
    u32 seed = 0x1337BEEF;
    u8 random_buf[128];

    for (int iter = 0; iter < 1000; iter++) {
        for (int b = 0; b < 128; b++) {
            random_buf[b] = (u8)(lcg_rand(&seed) & 0xFF);
        }

        JournalRecordV2 jrec;
        journal_record_v2_unpack(random_buf, &jrec);

        BackupManifest bman;
        backup_manifest_unpack(random_buf, &bman);

        MigrationReceipt rcpt;
        migration_receipt_unpack(random_buf, &rcpt);

        SessionCounterBlock sblk;
        session_counter_unpack(random_buf, &sblk);

        ConsolidationIntent cint;
        consolidation_intent_unpack(random_buf, &cint);

        RestoreIntent rint;
        restore_intent_unpack(random_buf, &rint);

        ConsolidationManifest cman;
        consolidation_manifest_unpack(random_buf, &cman);

        DetectedGameInfo ginfo;
        size_t rand_len = (size_t)(lcg_rand(&seed) % 128);
        game_detector_identify_from_memory(random_buf, rand_len, &ginfo);
    }
    ASSERT_TRUE(1);
}

void run_fuzzing_tests(void) {
    RUN_TEST(test_fuzzing_binary_parsers);
}
