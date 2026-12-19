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

OBJS = $(BUILD_DIR)/main.o $(BUILD_DIR)/sntp_player.o \
       $(BUILD_DIR)/platform/platform_n64.o $(BUILD_DIR)/platform/logo_n64.o $(BUILD_DIR)/data/ctn_data.o \
       $(BUILD_DIR)/save/sram.o $(BUILD_DIR)/menu/menu.o $(BUILD_DIR)/event/event_vm.o $(BUILD_DIR)/render2d/render2d.o \
       $(BUILD_DIR)/field/n2_scene.o

-include $(OBJS:.o=.d)

all: romfs ct64.z64 verify_rom

romfs:
	py tools/build_ctn.py
	py tools/build_romfs.py

ct64.z64: $(BUILD_DIR)/ct64.elf $(BUILD_DIR)/ct64.dfs

LOGO_SPRITES = $(patsubst assets/intro/%.png,$(N64_MKDFS_ROOT)/intro/%.sprite,$(wildcard assets/intro/*.png))
$(N64_MKDFS_ROOT)/intro/%.sprite: assets/intro/%.png
	@mkdir -p $(dir $@)
	$(N64_MKSPRITE) -o $(dir $@) $<

DFS_MEDIA := $(sort $(wildcard $(N64_MKDFS_ROOT)/* $(N64_MKDFS_ROOT)/*/* $(N64_MKDFS_ROOT)/*/*/*))
$(BUILD_DIR)/ct64.dfs: $(LOGO_SPRITES) $(DFS_MEDIA)

$(BUILD_DIR)/ct64.elf: $(OBJS)

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

verify_rom: ct64.z64
	py tools/verify_rom.py ct64.z64 $(N64_MKDFS_ROOT)

clean:
	rm -rf $(BUILD_DIR) ct64.z64

.PHONY: all clean verify_rom
