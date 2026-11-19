/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Session Manager Unit Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "session_manager.h"
#include "mock_pspkernel.h"

TEST_CASE(test_session_manager_lifecycle) {
    mock_vfs_reset();

    const char *counter_path = "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";
    SessionContext ctx1;

    /* First run: counter file does not exist */
    ASSERT_EQ(session_manager_init(&ctx1, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx1.session_id, 1);
    ASSERT_EQ(ctx1.is_degraded, 0);
    ASSERT_TRUE(ctx1.host_instance_id > 0);

    /* Second run: counter file exists */
    SessionContext ctx2;
    ASSERT_EQ(session_manager_init(&ctx2, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx2.session_id, 2);
    ASSERT_EQ(ctx2.is_degraded, 0);

    /* Third run: corrupt counter file exists */
    mock_vfs_write_file(counter_path, "corrupted_garbage_bytes", 23);
    SessionContext ctx3;
    ASSERT_EQ(session_manager_init(&ctx3, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx3.session_id, 1); /* reset to 1 */
}

TEST_CASE(test_session_manager_degraded_mode) {
    mock_vfs_reset();
    const char *counter_path = "ms0:/PSP/COMMON/GameDiary/db/session_counter.dat";

    /* Inject open failure on both read and write */
    mock_set_fail_open(2);

    SessionContext ctx;
    ASSERT_EQ(session_manager_init(&ctx, counter_path), GDIARY_OK);
    ASSERT_EQ(ctx.is_degraded, 1);
    ASSERT_TRUE((ctx.session_id & SESSION_DEGRADED_FLAG) != 0);
}

TEST_CASE(test_session_manager_rollback_checks) {
    mock_vfs_reset();
    SessionContext ctx;
    session_manager_init(&ctx, "ms0:/session.dat");

    /* Current session is 1 */
    ASSERT_EQ(session_manager_check_inter_session_rollback(&ctx, 0), 0);
    ASSERT_EQ(session_manager_check_inter_session_rollback(&ctx, ctx.session_id), 0);
    ASSERT_EQ(session_manager_check_inter_session_rollback(NULL, 1), 0);

    /* Second run makes session 2 */
    SessionContext ctx2;
    session_manager_init(&ctx2, "ms0:/session.dat");
    ASSERT_EQ(ctx2.session_id, 2);

    /* If memory has session 1, it's an inter-session rollback */
    ASSERT_EQ(session_manager_check_inter_session_rollback(&ctx2, 1), 1);

    /* Check restore from different run via simulated Save State */
    ASSERT_EQ(session_manager_is_restored_from_different_run(&ctx2), 0);
    session_manager_simulate_save_state_restore(0xDEADBEEFULL);
    ASSERT_EQ(session_manager_is_restored_from_different_run(&ctx2), 1);
    ASSERT_EQ(session_manager_is_restored_from_different_run(NULL), 0);

    /* Restore matching id */
    session_manager_simulate_save_state_restore(ctx2.host_instance_id);
    ASSERT_EQ(session_manager_is_restored_from_different_run(&ctx2), 0);
}

TEST_CASE(test_session_manager_recover_counter) {
    mock_vfs_reset();
    const char *counter_path = "ms0:/session.dat";

    ASSERT_EQ(session_manager_recover_counter(counter_path, 50), GDIARY_OK);

    SessionContext ctx;
    session_manager_init(&ctx, counter_path);
    ASSERT_EQ(ctx.session_id, 52); /* 51 + 1 */

    /* Recovery with write failure */
    mock_set_fail_open(1);
    ASSERT_EQ(session_manager_recover_counter(counter_path, 100), GDIARY_ERR_IO);

    /* Partial write */
    mock_set_write_limit(16);
    ASSERT_EQ(session_manager_recover_counter(counter_path, 100), GDIARY_ERR_IO);
    mock_set_write_limit(0);
}

void run_session_manager_tests(void) {
    RUN_TEST(test_session_manager_lifecycle);
    RUN_TEST(test_session_manager_degraded_mode);
    RUN_TEST(test_session_manager_rollback_checks);
    RUN_TEST(test_session_manager_recover_counter);
}
