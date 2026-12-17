TARGET = GameDiaryPPSSPP
OBJS = src/main.o src/poc_tests.o \
       src/journal_serialization.o \
       src/clock_provider.o \
       src/clock_filter.o \
       src/game_detector.o \
       src/session_manager.o \
       src/journal_engine.o \
       src/rollback_reconciler.o \
       src/persistence_manager.o \
       src/journal_consolidator.o \
       src/recovery_manager.o \
       src/journal_migrator.o \
       src/icon_capture.o \
       src/tracker_core.o \
       src/tracker_db.o \
       src/plugin_config.o \
       src/input_combo.o \
       src/osd_notification.o \
       src/real_clock.o \
       ../src/common/storage.o \
       ../src/common/utils.o \
       ../src/common/db_tx_recovery.o

INCDIR = include ../include ../lib
CFLAGS = -O2 -Os -G0 -Wall -Wextra -fshort-wchar -fno-pic -mno-check-zero-division -Iinclude -I../include -I../lib
ifeq ($(HOMOLOG),1)
OBJS += src/b7_homolog.o
CFLAGS += -DB7_HOMOLOG_HARNESS
endif
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

# Prevent build.mak from deleting EBOOT.PBP / PARAM.SFO on plugin clean
PSP_EBOOT = _dummy_eboot
PSP_EBOOT_SFO = _dummy_sfo

USE_PSPSDK_LIBC = 1
USE_PSPSDK_LIBS = 1

LDFLAGS += -nostartfiles

LIBS = -lpspge -lpsprtc -lpspctrl -lpspdisplay -lgcc

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
