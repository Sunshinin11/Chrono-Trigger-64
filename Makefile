BUILD_DIR = build/obj
N64_INST ?= C:/msys64/pyrite64-sdk
export N64_INST
LIBDRAGON_PREVIEW = 2

include $(N64_INST)/include/n64.mk

N64_ROM_TITLE = "CHRONO TRIGGER 64"
N64_ROM_SAVETYPE = sram256k
N64_ROM_EXPANSIONPAK = required
N64_MKDFS_ROOT = build/romfs

CFLAGS += -O2 -Wall -Wextra -Isrc -Ibuild/generated

OBJS = $(BUILD_DIR)/main.o $(BUILD_DIR)/psx_lz16.o $(BUILD_DIR)/psx_snes_bridge.o $(BUILD_DIR)/sntp_player.o \
       $(BUILD_DIR)/psx_aot_rt.o $(BUILD_DIR)/slus_aot.o $(BUILD_DIR)/kok_aot.o $(BUILD_DIR)/kaz_aot.o

all: ct64.z64 verify_rom

ct64.z64: $(BUILD_DIR)/ct64.dfs

$(BUILD_DIR)/ct64.elf: $(OBJS)

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/kok_aot.o: build/generated/kok_aot.c src/psx_aot_rt.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DPSX_FAST_INLINE -Wno-unused-label -Wno-unused-variable -Wno-infinite-recursion -c $< -o $@

$(BUILD_DIR)/%.o: build/generated/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wno-unused-label -Wno-unused-variable -Wno-infinite-recursion -c $< -o $@

verify_rom: ct64.z64
	py tools/verify_rom.py ct64.z64

clean:
	rm -rf $(BUILD_DIR) ct64.z64

.PHONY: all clean verify_rom
