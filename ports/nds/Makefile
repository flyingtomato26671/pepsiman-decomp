# Nintendo DS build (BlocksDS, ARM9 only). Not part of the matching build.
#   export BLOCKSDS=/opt/wonderful/thirdparty/blocksds/core   (the default)
#   make -C ports/nds          # -> ports/nds/build/pepsiman.nds
export BLOCKSDS            ?= /opt/wonderful/thirdparty/blocksds/core
export WONDERFUL_TOOLCHAIN ?= /opt/wonderful

NAME           := pepsiman
GAME_TITLE     := Pepsiman DS port
GAME_SUBTITLE1 := work in progress
GAME_SUBTITLE2 :=

BUILDDIR := build
OUTPUT   := $(BUILDDIR)/$(NAME)
SRCS     := $(wildcard src/*.c)
OBJS     := $(patsubst src/%.c,$(BUILDDIR)/%.o,$(SRCS))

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
           -Wl,-Map,$(OUTPUT).map -Wl,--start-group -lmm9 -lnds9 -lc -Wl,--end-group -specs=$(SPECS)

# The game's data, from the owner's own exe (never committed). Needs
# disk/SLPS_017.62 (tools/extract_exe.py). Checks that both generated files assemble.
GEN := $(BUILDDIR)/gen
AS  := $(PREFIX)as
.PHONY: gen
gen:
	cd ../.. && python3 -I ports/nds/tools/datagen.py --out ports/nds/$(GEN)
	cd $(GEN) && $(AS) -mcpu=arm946e-s -mthumb -o psxdata.o psxdata.s && $(AS) -mcpu=arm946e-s -mthumb -o psxsyms.o psxsyms.s
	@echo "gen OK: $(GEN)/psxdata.o $(GEN)/psxsyms.o"

.PHONY: all clean
all: $(OUTPUT).nds

$(OUTPUT).nds: $(OUTPUT).elf
	@echo "  NDSTOOL $@"
	$(NDSTOOL) -c $@ -7 $(ARM7ELF) -9 $< -b $(GAME_ICON) "$(GAME_TITLE);$(GAME_SUBTITLE1);$(GAME_SUBTITLE2)"

$(OUTPUT).elf: $(OBJS)
	@echo "  LD      $@"
	$(CC) -o $@ $(OBJS) $(LDFLAGS)

$(BUILDDIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

clean:
	rm -rf $(BUILDDIR)

-include $(OBJS:.o=.d)
