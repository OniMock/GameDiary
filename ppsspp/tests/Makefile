CC = gcc
CFLAGS = -std=c99 -Wall -Wextra -DTESTING -I./mock_include -I../include -I. -I../../include -I../../lib -fprofile-arcs -ftest-coverage -g -O0
LDFLAGS = -fprofile-arcs -ftest-coverage

SRCS = ../src/journal_serialization.c \
       ../src/clock_provider.c \
       ../src/clock_filter.c \
       ../src/game_detector.c \
       ../src/session_manager.c \
       ../src/journal_engine.c \
       ../src/rollback_reconciler.c \
       ../src/persistence_manager.c \
       ../src/journal_consolidator.c \
       ../src/recovery_manager.c \
       ../src/journal_migrator.c \
       ../src/icon_capture.c \
       ../src/tracker_core.c \
       ../src/tracker_db.c \
       ../src/plugin_config.c \
       ../src/input_combo.c \
       ../src/osd_notification.c \
       ../src/real_clock.c \
       ../src/main.c \
       ../../src/common/storage.c \
       ../../src/common/utils.c \
       ../../src/common/db_tx_recovery.c \
       mock_pspkernel.c \
       test_serialization.c \
       test_clock_filter.c \
       test_clock_provider.c \
       test_game_detector.c \
       test_session_manager.c \
       test_journal_engine.c \
       test_rollback_reconciler.c \
       test_persistence.c \
       test_journal_consolidator.c \
       test_recovery_manager.c \
       test_journal_migrator.c \
       test_icon_capture.c \
       test_tracker_core.c \
       test_plugin_config.c \
       test_module_lifecycle.c \
       test_fuzzing.c \
       test_input_combo.c \
       test_osd_notification.c \
       test_tracker_toggle.c \
       test_clock_integration.c \
       test_import_persistence.c \
       test_runner.c

OBJS = $(SRCS:.c=.o)

TARGET = test_runner

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

test: $(TARGET)
	./$(TARGET)
	@if command -v python3 >/dev/null 2>&1 && [ -f test_check_ppsspp_coverage.py ]; then \
		python3 -m unittest test_check_ppsspp_coverage.py; \
	fi

coverage: test
	@if command -v lcov >/dev/null 2>&1; then \
		lcov --capture --directory . --directory ../src --output-file coverage_raw.info --rc branch_coverage=1 --ignore-errors inconsistent,gcov,unused || \
		lcov --capture --directory . --directory ../src --output-file coverage_raw.info --rc lcov_branch_coverage=1; \
		lcov --remove coverage_raw.info '*/tests/*' '*/usr/*' '*/mock_pspkernel.h' --output-file coverage_ppsspp.info --rc branch_coverage=1 --ignore-errors inconsistent,unused || \
		lcov --remove coverage_raw.info '*/tests/*' '*/usr/*' '*/mock_pspkernel.h' --output-file coverage_ppsspp.info --rc lcov_branch_coverage=1; \
		genhtml coverage_ppsspp.info --output-directory coverage_html --branch-coverage || true; \
		lcov --list coverage_ppsspp.info --rc branch_coverage=1 || lcov --list coverage_ppsspp.info; \
	else \
		echo "====================================================="; \
		echo "  lcov not installed: executing direct gcov summary"; \
		echo "====================================================="; \
		gcov ../src/main.c ../src/tracker_core.c ../src/journal_engine.c ../src/journal_consolidator.c ../src/journal_serialization.c ../src/clock_filter.c ../src/clock_provider.c ../src/game_detector.c ../src/icon_capture.c ../src/journal_migrator.c ../src/persistence_manager.c ../src/plugin_config.c ../src/recovery_manager.c ../src/rollback_reconciler.c ../src/session_manager.c; \
	fi

clean:
	rm -rf $(TARGET) $(OBJS) *.gcno *.gcda ../src/*.gcno ../src/*.gcda ../../src/common/*.gcno ../../src/common/*.gcda coverage*.info coverage_html

.PHONY: all test coverage clean
