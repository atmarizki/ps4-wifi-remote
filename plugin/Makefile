TARGET_NAME := ps4_wifi_remote

ifndef OO_PS4_TOOLCHAIN
$(error OO_PS4_TOOLCHAIN environment variable is not set)
endif

TOOLCHAIN := $(OO_PS4_TOOLCHAIN)
BUILD_DIR := build
BIN_DIR   := bin

CC := clang
LD := ld.lld

CFLAGS := --target=x86_64-pc-freebsd12-elf \
          -fPIC -funwind-tables -O2 -Wall -Wextra \
          -isysroot $(TOOLCHAIN) \
          -isystem $(TOOLCHAIN)/include \
          -I../shared

LDFLAGS := -m elf_x86_64 -pie \
           --script $(TOOLCHAIN)/link.x \
           -e _init \
           --eh-frame-hdr \
           -L$(TOOLCHAIN)/lib \
           $(TOOLCHAIN)/lib/crtprx.o \
           -lSceLibcInternal -lkernel -lSceNetCtl -lSceSysmodule

SRCS := src/main.c ../shared/ps4_control.c ../shared/http_server.c
OBJS := $(BUILD_DIR)/main.o $(BUILD_DIR)/ps4_control.o $(BUILD_DIR)/http_server.o

all: $(BIN_DIR)/$(TARGET_NAME).prx

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BIN_DIR):
	@mkdir -p $(BIN_DIR)

$(BUILD_DIR)/main.o: src/main.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/ps4_control.o: ../shared/ps4_control.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/http_server.o: ../shared/http_server.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BIN_DIR)/$(TARGET_NAME).elf: $(OBJS) | $(BIN_DIR)
	$(LD) -o $@ $(OBJS) $(LDFLAGS)

$(BIN_DIR)/$(TARGET_NAME).prx: $(BIN_DIR)/$(TARGET_NAME).elf
	$(TOOLCHAIN)/bin/linux/create-fself -in=$< -out=$(BIN_DIR)/$(TARGET_NAME).oelf --lib=$@ --paid 0x3800000000000011

clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR)

.PHONY: all clean
