TITLE_ID    := WRMT00001
CONTENT_ID  := IV0000-$(TITLE_ID)_00-PS4WIFIREMOTE001
TITLE_NAME  := PS4 WiFi Remote
APP_VER     := 01.00
PKG_NAME    := PS4_WiFi_Remote.pkg

ifndef OO_PS4_TOOLCHAIN
$(error OO_PS4_TOOLCHAIN environment variable is not set)
endif

TOOLCHAIN := $(OO_PS4_TOOLCHAIN)
BUILD_DIR := build
OUT_DIR   := out

CC := clang
LD := ld.lld

CFLAGS := --target=x86_64-pc-freebsd12-elf \
          -fPIC -funwind-tables -O2 -Wall -Wextra \
          -isysroot $(TOOLCHAIN) \
          -isystem $(TOOLCHAIN)/include \
          -I../shared

LDFLAGS := -m elf_x86_64 -pie \
           --script $(TOOLCHAIN)/link.x \
           --eh-frame-hdr \
           -L$(TOOLCHAIN)/lib \
           $(TOOLCHAIN)/lib/crt1.o \
           -ljbc -lc -lkernel -lSceNetCtl -lSceSystemService -lSceSysmodule

OBJS := $(BUILD_DIR)/main.o $(BUILD_DIR)/ps4_control.o $(BUILD_DIR)/http_server.o

all: $(OUT_DIR)/$(PKG_NAME)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(OUT_DIR):
	@mkdir -p $(OUT_DIR)

sce_sys:
	@mkdir -p sce_sys sce_sys/about

sce_module:
	@mkdir -p sce_module

assets:
	@mkdir -p assets

$(BUILD_DIR)/main.o: src/main.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/ps4_control.o: ../shared/ps4_control.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/http_server.o: ../shared/http_server.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/app.elf: $(OBJS) | $(BUILD_DIR)
	$(LD) -o $@ $(OBJS) $(LDFLAGS)

eboot.bin: $(BUILD_DIR)/app.elf
	$(TOOLCHAIN)/bin/linux/create-fself -in=$< -out=$(BUILD_DIR)/app.oelf --eboot=$@ --paid 0x3800000000000011

sce_sys/icon0.png: scripts/make_icon.py | sce_sys
	python3 scripts/make_icon.py $@

sce_sys/param.sfo: | sce_sys
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_new $@
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value "$(APP_VER)"
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value "gd"
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value "$(CONTENT_ID)"
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ FORMAT --type Utf8 --maxsize 4 --value "obs"
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ PUBTOOLINFO --type Utf8 --maxsize 512 --value "sdk_ver=05050000"
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value "$(TITLE_NAME)"
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value "$(TITLE_ID)"
	$(TOOLCHAIN)/bin/linux/PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value "$(APP_VER)"

assets/ps4_wifi_remote.prx: ../plugin/bin/ps4_wifi_remote.prx | assets
	cp $< $@

stage_modules:
	@mkdir -p sce_module sce_sys/about
	@python3 scripts/make_icon.py sce_sys/icon0.png
	@LIBC=$$(find $(TOOLCHAIN) -name "libc.prx" | head -n 1); \
	if [ -n "$$LIBC" ]; then cp "$$LIBC" sce_module/libc.prx; fi
	@FIOS=$$(find $(TOOLCHAIN) -name "libSceFios2.prx" | head -n 1); \
	if [ -n "$$FIOS" ]; then cp "$$FIOS" sce_module/libSceFios2.prx; fi
	@RIGHT=$$(find $(TOOLCHAIN) -name "right.sprx" | head -n 1); \
	if [ -n "$$RIGHT" ]; then cp "$$RIGHT" sce_sys/about/right.sprx; fi

pkg.gp4: eboot.bin sce_sys/param.sfo sce_sys/icon0.png assets/ps4_wifi_remote.prx stage_modules
	@FILES="eboot.bin sce_sys/param.sfo sce_sys/icon0.png assets/ps4_wifi_remote.prx"; \
	if [ -f sce_sys/about/right.sprx ]; then FILES="$$FILES sce_sys/about/right.sprx"; fi; \
	if [ -f sce_module/libc.prx ]; then FILES="$$FILES sce_module/libc.prx"; fi; \
	if [ -f sce_module/libSceFios2.prx ]; then FILES="$$FILES sce_module/libSceFios2.prx"; fi; \
	echo "Packaging files: $$FILES"; \
	$(TOOLCHAIN)/bin/linux/create-gp4 -out $@ --content-id=$(CONTENT_ID) --files "$$FILES"

$(OUT_DIR)/$(PKG_NAME): pkg.gp4 | $(OUT_DIR)
	$(TOOLCHAIN)/bin/linux/PkgTool.Core pkg_build $< $(OUT_DIR)
	@mv -f $(OUT_DIR)/$(CONTENT_ID).pkg $(OUT_DIR)/$(PKG_NAME) 2>/dev/null || true

clean:
	rm -rf $(BUILD_DIR) $(OUT_DIR) eboot.bin pkg.gp4 sce_sys sce_module assets

.PHONY: all clean stage_modules
