BUILD_DIR = build/obj
N64_INST ?= C:/msys64/pyrite64-sdk
export N64_INST
LIBDRAGON_PREVIEW = 2

include $(N64_INST)/include/n64.mk

N64_ROM_TITLE = "CHRONO TRIGGER 64"
N64_ROM_SAVETYPE = sram256k
N64_ROM_EXPANSIONPAK = required
N64_MKDFS_ROOT = build/romfs

CFLAGS += -O2 -Wall -Wextra -MMD -MP -Isrc -Ibuild/generated $(EXTRA_CFLAGS)
N64_CFLAGS += -O2 -Wall -Wextra -MMD -MP -Isrc -Ibuild/generated $(EXTRA_CFLAGS)

OBJS = $(BUILD_DIR)/main.o $(BUILD_DIR)/psx_lz16.o $(BUILD_DIR)/psx_snes_bridge.o $(BUILD_DIR)/sntp_player.o \
       $(BUILD_DIR)/psx_aot_rt.o $(BUILD_DIR)/slus_aot.o \
       $(BUILD_DIR)/platform/platform_n64.o $(BUILD_DIR)/platform/logo_n64.o $(BUILD_DIR)/data/ctn_data.o \
       $(BUILD_DIR)/event/event_vm.o $(BUILD_DIR)/render2d/render2d.o $(BUILD_DIR)/field/n1_scene.o \
       $(BUILD_DIR)/field/n2_scene.o

-include $(OBJS:.o=.d)

OVL_NAMES = kok kaz btl menu movie mc_read
DSOS      = $(patsubst %,$(N64_MKDFS_ROOT)/ovl/%.dso,$(OVL_NAMES))

all: romfs aot ct64.z64 verify_rom

romfs:
	py tools/build_ctn.py
	py tools/build_romfs.py

aot: build/generated/slus_aot.c

build/generated/slus_aot.c:
	py tools/mips2c.py

ct64.z64: $(BUILD_DIR)/ct64.elf $(BUILD_DIR)/ct64.dfs $(BUILD_DIR)/ct64.msym

LOGO_SPRITES = $(patsubst assets/intro/%.png,$(N64_MKDFS_ROOT)/intro/%.sprite,$(wildcard assets/intro/*.png))
$(N64_MKDFS_ROOT)/intro/%.sprite: assets/intro/%.png
	@mkdir -p $(dir $@)
	$(N64_MKSPRITE) -o $(dir $@) $<

DFS_MEDIA := $(sort $(wildcard $(N64_MKDFS_ROOT)/* $(N64_MKDFS_ROOT)/*/* $(N64_MKDFS_ROOT)/*/*/*))
$(BUILD_DIR)/ct64.dfs: $(DSOS) $(LOGO_SPRITES) $(DFS_MEDIA)

$(BUILD_DIR)/ct64.externs: $(DSOS)
	@mkdir -p $(dir $@)
	@echo "    [DSOEXTERN] $@"
	$(N64_DSOEXTERN) -o $@ $^

$(BUILD_DIR)/ct64.elf: $(OBJS) $(BUILD_DIR)/ct64.externs

$(BUILD_DIR)/ct64.msym: $(BUILD_DIR)/ct64.elf $(BUILD_DIR)/ct64.externs
	@mkdir -p $(dir $@)
	@echo "    [MSYM] $@"
	$(N64_DSOMSYM) -e "$(BUILD_DIR)/ct64.externs" "$(BUILD_DIR)/ct64.elf" $@

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/slus_aot.o: build/generated/slus_aot.c src/psx_aot_rt.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DPSX_FAST_INLINE_ALL -Wno-unused-label -Wno-unused-variable -Wno-infinite-recursion -c $< -o $@

$(BUILD_DIR)/dso/kok_aot.o: build/generated/kok_aot.c src/psx_aot_rt.h
	@mkdir -p $(dir $@)
	$(N64_CC) $(patsubst -O2,-Os,$(N64_CFLAGS)) -G 0 -DN64_DSO -DPSX_FAST_INLINE_ALL -Wno-unused-label -Wno-unused-variable -Wno-infinite-recursion -c $< -o $@

$(BUILD_DIR)/dso/%_aot.o: build/generated/%_aot.c src/psx_aot_rt.h
	@mkdir -p $(dir $@)
	$(N64_CC) $(patsubst -O2,-Os,$(N64_CFLAGS)) -G 0 -DN64_DSO -DPSX_FAST_INLINE_ALL -Wno-unused-label -Wno-unused-variable -Wno-infinite-recursion -c $< -o $@

$(N64_MKDFS_ROOT)/ovl/btl.dso: N64_ROM_DSOCOMPRESS = 0

$(DSOS): $(N64_MKDFS_ROOT)/ovl/%.dso: $(BUILD_DIR)/dso/%_aot.o $(N64_LIBDIR)/dso.ld
	$(eval DSO_ELF=$(BUILD_DIR)/dso_elf/$*.elf)
	@mkdir -p $(dir $@) $(dir $(DSO_ELF))
	@echo "    [DSO] $@"
	$(N64_LD) $(N64_DSOLDFLAGS) -Map=$(basename $(DSO_ELF)).map -o $(DSO_ELF) $(filter %.o, $^)
	$(N64_SIZE) -G $(DSO_ELF)
	$(N64_DSO) -o $(dir $@) -c $(N64_ROM_DSOCOMPRESS) $(DSO_ELF)
	$(N64_SYM) --all $(DSO_ELF) $(BUILD_DIR)/dso_elf/$*.dso.sym

verify_rom: ct64.z64
	py tools/verify_rom.py ct64.z64 $(N64_MKDFS_ROOT)

clean:
	rm -rf $(BUILD_DIR) ct64.z64 $(N64_MKDFS_ROOT)/ovl

.PHONY: all clean verify_rom
