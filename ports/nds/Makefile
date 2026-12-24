# Nintendo DS build (BlocksDS). Not part of the matching build.
#   make -C ports/nds
# BLOCKSDS defaults to /opt/blocksds/core.
BLOCKSDS ?= /opt/blocksds/core
BLOCKSDSEXT ?= /opt/blocksds/external

NAME     := pepsiman
GAME_TITLE := Pepsiman DS port
GAME_SUBTITLE1 := work in progress

SOURCEDIRS := src
INCLUDEDIRS := src
GFXDIRS :=
BINDIRS :=
AUDIODIRS :=
ARM9ELF :=
CFLAGS += -O2 -std=gnu11 -Wall -Wno-unused

include $(BLOCKSDS)/sys/default_makefiles/rom_arm9only/Makefile
