BUILD_DIR = build/obj
N64_INST ?= C:/msys64/pyrite64-sdk
LIBDRAGON_PREVIEW = 2

include $(N64_INST)/include/n64.mk

N64_ROM_TITLE = "CHRONO TRIGGER 64"
N64_ROM_SAVETYPE = sram256k
N64_ROM_EXPANSIONPAK = required
N64_MKDFS_ROOT = build/romfs

CFLAGS += -O2 -Wall -Wextra -Isrc

OBJS = $(BUILD_DIR)/main.o $(BUILD_DIR)/psx_lz16.o $(BUILD_DIR)/psx_snes_bridge.o $(BUILD_DIR)/sntp_player.o

all: ct64.z64

ct64.z64: $(N64_ROM_TITLE_DEP) $(BUILD_DIR)/ct64.dfs $(BUILD_DIR)/ct64.elf
	@echo "    [ROM] $@"
	$(N64_TOOL) $(N64_TOOL_FLAGS) -o $@ $(BUILD_DIR)/ct64.elf $(BUILD_DIR)/ct64.dfs

$(BUILD_DIR)/ct64.dfs: $(wildcard $(N64_MKDFS_ROOT)/*)
	@mkdir -p $(dir $@)
	$(N64_MKDFS) $@ $(N64_MKDFS_ROOT)

$(BUILD_DIR)/ct64.elf: $(OBJS)

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD_DIR) ct64.z64

.PHONY: all clean
