BUILD_DIR = build/obj
N64_INST ?= /opt/libdragon
export N64_INST
LIBDRAGON_PREVIEW = 2

include $(N64_INST)/include/n64.mk

N64_ROM_TITLE = "CHRONO TRIGGER 64"
N64_ROM_SAVETYPE = sram256k
N64_ROM_EXPANSIONPAK = required
N64_MKDFS_ROOT = build/romfs

CFLAGS += -O2 -Wall -Wextra -Isrc -Ibuild/generated $(EXTRA_CFLAGS)
N64_CFLAGS += -O2 -Wall -Wextra -Isrc -Ibuild/generated $(EXTRA_CFLAGS)

OBJS = $(BUILD_DIR)/main.o $(BUILD_DIR)/psx_lz16.o $(BUILD_DIR)/sntp_player.o \
       $(BUILD_DIR)/psx_aot_rt.o $(BUILD_DIR)/slus_aot.o \
       $(BUILD_DIR)/platform/logo_n64.o $(BUILD_DIR)/save/sram.o

OVL_NAMES = kok kaz btl menu movie mc_read minigame
DSOS      = $(patsubst %,$(N64_MKDFS_ROOT)/ovl/%.dso,$(OVL_NAMES))

all: romfs aot ct64.z64 verify_rom

romfs:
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

NATIVE_BUILD := $(BUILD_DIR)/native
NATIVE_OBJS := \
	$(NATIVE_BUILD)/main.o \
	$(NATIVE_BUILD)/platform/logo_n64.o \
	$(NATIVE_BUILD)/platform/platform_n64.o \
	$(NATIVE_BUILD)/save/sram.o \
	$(NATIVE_BUILD)/psx_lz16.o \
	$(NATIVE_BUILD)/hal/hal_pad.o \
	$(NATIVE_BUILD)/hal/hal_spu.o \
	$(NATIVE_BUILD)/hal/hal_fmv.o \
	$(NATIVE_BUILD)/hal/hal_cd_dfs.o \
	$(NATIVE_BUILD)/hal/hal_gfx_rdp.o \
	$(NATIVE_BUILD)/hal/hal_native_rt.o \
	$(NATIVE_BUILD)/slus_native.o \
	$(NATIVE_BUILD)/kok_native_0.o \
	$(NATIVE_BUILD)/kok_native_1.o \
	$(NATIVE_BUILD)/kok_native_2.o \
	$(NATIVE_BUILD)/kok_native_3.o \
	$(NATIVE_BUILD)/kok_native_4.o \
	$(NATIVE_BUILD)/kok_native_5.o \
	$(NATIVE_BUILD)/kok_native_6.o \
	$(NATIVE_BUILD)/kok_native_7.o \
	$(NATIVE_BUILD)/ct_indirect_dispatch.o

NATIVE_OBJS += $(NATIVE_BUILD)/movie_native.o $(NATIVE_BUILD)/mc_read_native.o
ifndef FIELD_ONLY
NATIVE_OBJS += $(foreach o,minigame_native_0 minigame_native_1 minigame_native_2 minigame_native_3,$(NATIVE_BUILD)/$(o).o)
else
NATIVE_OBJS += $(NATIVE_BUILD)/field_stubs.o
endif

build/field_stubs.c: build/generated/ct_indirect_dispatch.c tools/gen_field_stubs.py
	python3 -I tools/gen_field_stubs.py $< $@

$(NATIVE_BUILD)/field_stubs.o: build/field_stubs.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(NATIVE_BUILD)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DCT_NATIVE_FIELD -Isrc -c $< -o $@

$(NATIVE_BUILD)/%.o: build/generated/%.c
	@mkdir -p $(dir $@)
	$(CC) $(patsubst -O2,-Os,$(CFLAGS)) -DCT_NATIVE_FIELD -Isrc -Ibuild/generated -Wno-unused-label -Wno-unused-variable -Wno-infinite-recursion -Wno-stringop-overflow -Wno-array-bounds -c $< -o $@

$(BUILD_DIR)/ct64_native.elf: $(NATIVE_OBJS)

ct64_native.z64: N64_ROM_TITLE = "CHRONO TRIGGER 64"
ct64_native.z64: N64_ROM_SAVETYPE = sram256k
ct64_native.z64: N64_ROM_EXPANSIONPAK = required
ct64_native.z64: $(BUILD_DIR)/ct64_native.elf $(BUILD_DIR)/ct64.dfs

clean:
	rm -rf $(BUILD_DIR) ct64.z64 $(N64_MKDFS_ROOT)/ovl

.PHONY: all clean verify_rom
