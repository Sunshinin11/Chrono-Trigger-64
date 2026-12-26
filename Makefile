BUILD_DIR = build/obj
N64_INST ?= /opt/libdragon
export N64_INST
LIBDRAGON_PREVIEW = 2

include $(N64_INST)/include/n64.mk

N64_ROM_TITLE = "CHRONO TRIGGER 64"
N64_ROM_SAVETYPE = sram256k
N64_ROM_EXPANSIONPAK = required
N64_MKDFS_ROOT = build/fs2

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
	$(NATIVE_BUILD)/hal/hal_psyq_direct.o \
	$(NATIVE_BUILD)/hal/hal_mcard.o \
	$(BUILD_DIR)/src/hal/rsp_spu.o \
	$(BUILD_DIR)/src/hal/rsp_rev.o \
	$(NATIVE_BUILD)/hal/ct_lang.o \
	$(NATIVE_BUILD)/slus_native.o \
	$(NATIVE_BUILD)/ct_indirect_dispatch.o

# Ordem do codigo para o cache de instrucoes (tools/icache_layout): LAYOUT_DIR=none liga na ordem natural do linker
LAYOUT_DIR ?= tools/icache_layout/order
ct64_native.z64: N64_LDFLAGS := $(filter-out -Tn64.ld,$(N64_LDFLAGS)) -Ttools/ct64.ld --wrap=memalign --wrap=free
ct64_native.z64: N64_LDFLAGS += $(if $(wildcard $(LAYOUT_DIR)/main.ld),--section-ordering-file=$(LAYOUT_DIR)/main.ld)
$(BUILD_DIR)/ct64_native.elf: $(wildcard $(LAYOUT_DIR)/main.ld)

# Overlays nativos: cada um e um DSO carregado da ROM so quando ativo (so um ocupa a RAM por vez).
NOVL_PARTS_kok      = 0 1 2 3 4 5 6 7
NOVL_PARTS_minigame = 0 1 2 3
NOVL_PARTS_menu     = 0 1 2 3 4 5 6 7
NOVL_PARTS_kaz       = 0 1 2 3 4 5 6 7
NOVL_PARTS_movie    =
NOVL_PARTS_mc_read  =
NOVL_PARTS_mc_write =
NOVL_PARTS_mc_systm =
NOVL_PARTS_warp     = 0 1
NOVL_PARTS_omake    = 0 1
NOVL_PARTS_staff    = 0 1
NOVL_PARTS_sysdemo  =
NOVL_PARTS_btl      = 0 1 2 3 4 5 6 7
NDSO_COMP_btl = 1   # btl.dso comprimido na ROM (descomprime no dlopen): sem isso a ROM passa de 66,9 MB
NOVL_NAMES = kok minigame menu movie mc_read kaz mc_write mc_systm warp omake staff sysdemo btl
NDSO_BUILD := $(BUILD_DIR)/ndso
NDSOS = $(patsubst %,$(N64_MKDFS_ROOT)/novl/%.dso,$(NOVL_NAMES))

define NDSO_RULE
NDSO_OBJS_$(1) = $$(if $$(wildcard $$(LAYOUT_DIR)/$(1)_pad.S),$$(NDSO_BUILD)/$(1)_pad.o) $$(NDSO_BUILD)/$(1)_dispatch.o $$(if $$(NOVL_PARTS_$(1)),$$(foreach o,$$(NOVL_PARTS_$(1)),$$(NDSO_BUILD)/$(1)_native_$$(o).o),$$(NDSO_BUILD)/$(1)_native.o)
$$(N64_MKDFS_ROOT)/novl/$(1).dso: $$(NDSO_OBJS_$(1)) $$(N64_LIBDIR)/dso.ld $$(wildcard $$(LAYOUT_DIR)/$(1).ld)
	$$(eval DSO_ELF=$$(BUILD_DIR)/ndso_elf/$(1).elf)
	@mkdir -p $$(dir $$@) $$(dir $$(DSO_ELF))
	@echo "    [DSO] $$@"
	$$(N64_LD) $$(N64_DSOLDFLAGS) $$(if $$(wildcard $$(LAYOUT_DIR)/$(1).ld),--section-ordering-file=$$(LAYOUT_DIR)/$(1).ld) -Map=$$(basename $$(DSO_ELF)).map -o $$(DSO_ELF) $$(NDSO_OBJS_$(1))
	$$(N64_SIZE) -G $$(DSO_ELF)
	$$(N64_DSO) -o $$(dir $$@) -c $$(or $$(NDSO_COMP_$(1)),0) $$(DSO_ELF)
endef
$(foreach n,$(NOVL_NAMES),$(eval $(call NDSO_RULE,$(n))))

$(NDSO_BUILD)/%_pad.o: $(LAYOUT_DIR)/%_pad.S
	@mkdir -p $(dir $@)
	$(N64_CC) -c -o $@ $<

# btl: so o simbolo de entrada fica exportado (a tabela de simbolos exportados de ~2000 funcoes custava ~58 KB residentes no heap do dlopen)
$(NDSO_BUILD)/btl_%.o: EXTRA_DSO_FLAGS = -fvisibility=hidden
$(NDSO_BUILD)/%.o: build/generated/%.c
	@mkdir -p $(dir $@)
	$(N64_CC) $(patsubst -O2,-Os,$(N64_CFLAGS)) -G 0 -DN64_DSO -DCT_NATIVE_FIELD -DCT_GEN_CODE -Wno-unused-label -Wno-unused-variable -Wno-infinite-recursion -Wno-stringop-overflow -Wno-array-bounds $(EXTRA_DSO_FLAGS) -c $< -o $@

$(BUILD_DIR)/ct64_native.externs: $(NDSOS)
	@mkdir -p $(dir $@)
	@echo "    [DSOEXTERN] $@"
	$(N64_DSOEXTERN) -o $@ $^

$(BUILD_DIR)/ct64_native.msym: $(BUILD_DIR)/ct64_native.elf $(BUILD_DIR)/ct64_native.externs

$(NATIVE_BUILD)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DCT_NATIVE_FIELD -Isrc -c $< -o $@

$(NATIVE_BUILD)/%.o: build/generated/%.c
	@mkdir -p $(dir $@)
	$(CC) $(patsubst -O2,-Os,$(CFLAGS)) -DCT_NATIVE_FIELD -DCT_GEN_CODE -Isrc -Ibuild/generated -Wno-unused-label -Wno-unused-variable -Wno-infinite-recursion -Wno-stringop-overflow -Wno-array-bounds -c $< -o $@

$(BUILD_DIR)/ct64_native.elf: $(NATIVE_OBJS) $(BUILD_DIR)/ct64_native.externs
$(BUILD_DIR)/ct64_native.dfs: $(NDSOS) $(LOGO_SPRITES) $(DFS_MEDIA)

ct64_native.z64: N64_ROM_TITLE = "CHRONO TRIGGER 64"
ct64_native.z64: N64_ROM_SAVETYPE = sram256k
ct64_native.z64: N64_ROM_EXPANSIONPAK = required
ct64_native.z64: $(BUILD_DIR)/ct64_native.elf $(BUILD_DIR)/ct64_native.dfs $(BUILD_DIR)/ct64_native.msym

clean:
	rm -rf $(BUILD_DIR) ct64.z64 $(N64_MKDFS_ROOT)/ovl

.PHONY: all clean verify_rom
