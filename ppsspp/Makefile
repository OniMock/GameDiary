TARGET = GameDiaryPPSSPP
OBJS = src/main.o src/poc_tests.o

INCDIR = include ../include
CFLAGS = -O2 -Os -G0 -Wall -Wextra -fshort-wchar -fno-pic -mno-check-zero-division -Iinclude -I../include
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

USE_PSPSDK_LIBC = 1
USE_PSPSDK_LIBS = 1

LIBS = -lpsprtc -lpspctrl -lpspdisplay -lgcc

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
