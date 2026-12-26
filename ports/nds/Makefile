# Nintendo DS build (BlocksDS, ARM9 only). Not part of the matching build.
#   export BLOCKSDS=/opt/wonderful/thirdparty/blocksds/core   (the default)
#   make -C ports/nds          # -> ports/nds/build/pepsiman.nds
export BLOCKSDS            ?= /opt/wonderful/thirdparty/blocksds/core
export WONDERFUL_TOOLCHAIN ?= /opt/wonderful

.DEFAULT_GOAL := all

NAME           := pepsiman
GAME_TITLE     := Pepsiman DS port
GAME_SUBTITLE1 := work in progress
GAME_SUBTITLE2 :=

BUILDDIR := build
OUTPUT   := $(BUILDDIR)/$(NAME)
ROOT     := ../..
PSYZ     := psyz
GEN      := $(BUILDDIR)/gen

# The DS layer, the game's own C (src/ and the overlays), psyz's pieces
DS_SRCS   := $(wildcard src/*.c)
GAME_SRCS := $(sort $(wildcard $(ROOT)/src/*.c))  # overlays: M3
PSYZ_SRCS := $(PSYZ)/psyz/src/psyz/libgte.c $(PSYZ)/psyz/src/psyz/libgte_sw_sqrt.c \
             $(PSYZ)/decomp/src/libgte/ratan.c $(PSYZ)/decomp/src/libgte/msc02.c $(PSYZ)/decomp/src/libc2/rand.c
BASE_OBJS := $(patsubst src/%.c,$(BUILDDIR)/ds/%.o,$(DS_SRCS)) \
        $(patsubst $(ROOT)/src/%.c,$(BUILDDIR)/game/%.o,$(GAME_SRCS)) \
        $(patsubst $(PSYZ)/%.c,$(BUILDDIR)/psyz/%.o,$(PSYZ_SRCS))
# overlays: compiled raw, then renamed per overlay (tools/ovlgen.py)
OVL_SRCS := $(sort $(wildcard $(ROOT)/src/ovl/ovl[0-9]*.c))
OVL_RAW  := $(patsubst $(ROOT)/src/ovl/%.c,$(BUILDDIR)/ovlraw/%.o,$(OVL_SRCS))
OVL_OBJS := $(patsubst $(ROOT)/src/ovl/%.c,$(BUILDDIR)/ovl/%.o,$(OVL_SRCS)) $(BUILDDIR)/ovl/dispatch.o
OBJS := $(BASE_OBJS) $(OVL_OBJS) $(GEN)/psxdata.o

ARM7ELF   ?= $(BLOCKSDS)/sys/arm7/main_core/arm7_maxmod.elf
GAME_ICON ?= $(BLOCKSDS)/sys/icon.gif
SPECS     ?= $(BLOCKSDS)/sys/crts/ds_arm9.specs
NDSTOOL   ?= $(BLOCKSDS)/tools/ndstool/ndstool

PREFIX := $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-arm-none-eabi/bin/arm-none-eabi-
# wf-pacman installs may put the toolchain on PATH instead
ifeq ($(wildcard $(PREFIX)gcc),)
PREFIX := arm-none-eabi-
endif
CC := $(PREFIX)gcc

ARCH := -mthumb -mcpu=arm946e-s+nofp

CFLAGS := -std=gnu11 -O2 -g $(ARCH) -ffunction-sections -fdata-sections -specs=$(SPECS) \
          -D__NDS__ -D__BLOCKSDS__ -Isrc \
          -I$(BLOCKSDS)/libs/libnds/include -I$(BLOCKSDS)/libs/maxmod/include -Wall -Wno-unused

LDFLAGS := $(ARCH) -L$(BLOCKSDS)/libs/libnds/lib -L$(BLOCKSDS)/libs/maxmod/lib -Wl,--gc-sections \
           -Wl,--wrap=LoadOverlay -Wl,--wrap=PlayMovie -Wl,-Map,$(OUTPUT).map -Wl,--start-group -lmm9 -lnds9 -lc -lgcc -Wl,--end-group -specs=$(SPECS)

# The game's data, from the owner's own exe (never committed): needs
# disk/SLPS_017.62 (tools/extract_exe.py). The globals the game's own C defines
# are listed first (cdefs.txt); datagen defines the rest and points the data's
# pointers at the C ones.
NM := $(PREFIX)nm
AS := $(PREFIX)as
CODE_OBJS := $(BASE_OBJS) $(OVL_OBJS)

$(GEN)/cdefs.txt: $(CODE_OBJS)
	@mkdir -p $(GEN)
	$(NM) -S --defined-only $(CODE_OBJS) | awk '(NF==4 || NF==3) && $$(NF-1) ~ /^[A-Z]$$/ {print $$NF, (NF==4 ? $$2 : "0")}' > $@

$(GEN)/psxdata.s: $(GEN)/cdefs.txt tools/datagen.py $(ROOT)/config/symbols.slps01762.pepsiman.txt
	cd $(ROOT) && python3 -I ports/nds/tools/datagen.py --out ports/nds/$(GEN) --cdefs ports/nds/$(GEN)/cdefs.txt

$(GEN)/psxdata.o: $(GEN)/psxdata.s
	cd $(GEN) && $(AS) -mcpu=arm946e-s -mthumb -o psxdata.o psxdata.s

.PHONY: gen
gen: $(GEN)/psxdata.o
	@echo "gen OK: $(GEN)/psxdata.o"

GAME_FLAGS := -std=gnu89 -w -O2 -D__psyz -DHOST_BUILD -I compat -I $(ROOT)/include -I $(PSYZ)/psyz/include -I $(ROOT)/src \
              -Wno-incompatible-pointer-types -Wno-int-conversion -Wno-implicit-function-declaration -Wno-return-mismatch
PSYZ_FLAGS := -std=gnu11 -w -O2 -D__psyz -I compat -I $(PSYZ)/psyz/include -I $(PSYZ)/psyz/src -I $(PSYZ)/psyz/src/psyz \
              -I $(PSYZ)/decomp/include -I $(PSYZ)/decomp/src

# the game's main() is the DS program's pepsi_main()
$(BUILDDIR)/game/main.o: GAME_EXTRA := -Dmain=pepsi_main

$(BUILDDIR)/game/%.o: $(ROOT)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ARCH) -ffunction-sections -fdata-sections $(GAME_FLAGS) $(GAME_EXTRA) -MMD -MP -c -o $@ $<

# the hot code is built as ARM, not Thumb: the ARM946E has smull/umull and the 64-bit maths of the GTE and of the
# native drawing would otherwise be library calls (Thumb-1 has no long multiply)
ARCH_ARM := -marm -mcpu=arm946e-s+nofp
$(BUILDDIR)/psyz/%.o: ARCH := $(ARCH_ARM)
$(BUILDDIR)/ds/gx_draw.o: CFLAGS += -marm
$(BUILDDIR)/psyz/%.o: $(PSYZ)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ARCH) -ffunction-sections -fdata-sections $(PSYZ_FLAGS) -MMD -MP -c -o $@ $<

# the stand-ins for Psy-Q (psyq_stubs.c, pq_*.c) see the game's headers
# (compat first), like the game; the other src/ files see libnds
$(BUILDDIR)/ds/psyq_stubs.o: src/psyq_stubs.c
	@mkdir -p $(dir $@)
	$(CC) $(ARCH) $(GAME_FLAGS) -I src -MMD -MP -c -o $@ $<
$(BUILDDIR)/ds/pq_%.o: src/pq_%.c
	@mkdir -p $(dir $@)
	$(CC) $(ARCH) $(GAME_FLAGS) -I src -MMD -MP -c -o $@ $<

$(BUILDDIR)/ovlraw/%.o: $(ROOT)/src/ovl/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ARCH) -ffunction-sections -fdata-sections $(GAME_FLAGS) -MMD -MP -c -o $@ $<

OBJCOPY := $(PREFIX)objcopy
$(BUILDDIR)/ovl/dispatch.s: $(OVL_RAW) $(BASE_OBJS) tools/ovlgen.py
	@mkdir -p $(dir $@)
	python3 -I tools/ovlgen.py --nm $(PREFIX)nm --out $(BUILDDIR)/ovl --ovl $(OVL_RAW) --other $(BASE_OBJS) --syms $(ROOT)/config/symbols.slps01762.pepsiman.txt --ovl-syms $(ROOT)/config/ovl

$(BUILDDIR)/ovl/dispatch.o: $(BUILDDIR)/ovl/dispatch.s
	$(AS) -mcpu=arm946e-s -o $@ $<

$(BUILDDIR)/ovl/%.o: $(BUILDDIR)/ovlraw/%.o $(BUILDDIR)/ovl/dispatch.s
	$(OBJCOPY) --redefine-syms=$(BUILDDIR)/ovl/redef_$*.o.txt $< $@

.PHONY: all clean
all: $(OUTPUT).nds

$(OUTPUT).nds: $(OUTPUT).elf
	@echo "  NDSTOOL $@"
	$(NDSTOOL) -c $@ -7 $(ARM7ELF) -9 $< -b $(GAME_ICON) "$(GAME_TITLE);$(GAME_SUBTITLE1);$(GAME_SUBTITLE2)"

$(OUTPUT).elf: $(OBJS)
	@echo "  LD      $@"
	$(CC) -o $@ $(OBJS) $(LDFLAGS)

$(BUILDDIR)/ds/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

clean:
	rm -rf $(BUILDDIR)

-include $(OBJS:.o=.d)
